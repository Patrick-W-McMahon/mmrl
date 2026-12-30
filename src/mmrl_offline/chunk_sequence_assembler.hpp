// chunk_sequence_assembler.hpp: (2) bounded chunk sequence assembler for
// arbitrary synthetic binary records. C++17. Internal only, no external I/O.
//
// One record at a time: begin_record(id, total) declares how many chunks the
// record has; add_chunk() takes chunks in any order; assemble() writes the
// chunks joined in index order once every index has arrived. Record IDs must
// be nonzero and strictly increase for this instance; finishing/abandoning a
// record never re-enables the same ID. A rejected begin does not consume its ID.
// This is an instance-local sequence, not global identity or authentication.
//
// Outcomes of add_chunk, all explicit:
//  - Accepted / AcceptedCompletes: a new index was stored (the second form
//    when it was the last one missing). `reordered` counts accepted chunks
//    whose index is lower than the greatest previously accepted index.
//  - DuplicateIgnored: the index was already stored with identical bytes. Nothing
//    changes but the duplicate counter.
//  - Refused with Conflict: same index, different bytes. Refused/conflict counters change.
//  - Refused with IndexOutOfRange, ChunkTooLarge, RecordTooLarge, WrongRecord,
//    NoRecord. Only the refused counter changes; outcome, if given, is set to None.
// Missing chunks are listed by missing(). abandon() cancels the record and
// frees its space; it is the only way to give up on an incomplete record.
//
// Storage (one arena and one table) is allocated at construction with nothrow
// new; no later call allocates. Not thread safe. The arena has a 16 MiB
// per-instance ceiling, not a process/global allocation budget. Logical
// vacated arena bytes are zeroed, not a cryptographic secure wipe.
// Callers must provide valid full-length source ranges on paths that access
// data; destination/outcome/size output ranges must be valid and independent
// of each other, source ranges and assembler internals. No arbitrary pointer
// validation is attempted. Zero-length operations do not dereference data.
// stats().refused counts mutating-operation refusals (begin/add/assemble),
// not read-only missing() or abandon() on invalid construction. Counters
// saturate; a rejected add writes None to outcome when supplied; assemble
// writes required on Ok/BufferTooSmall only; missing writes count on Ok only.
#ifndef MMRL_OFFLINE_CHUNK_SEQUENCE_ASSEMBLER_HPP
#define MMRL_OFFLINE_CHUNK_SEQUENCE_ASSEMBLER_HPP
#include <cstddef>
#include <cstdint>

namespace mmrl_offline {

constexpr std::uint32_t kMaxChunksPerRecord = 1024;
constexpr std::size_t kMaxAssemblerRecordBytes = std::size_t{16} * 1024u * 1024u;

struct ChunkAssemblerLimits {
  std::uint32_t max_chunks = 64;         // 1..kMaxChunksPerRecord
  std::size_t max_chunk_bytes = 4096;    // >= 1
  std::size_t max_record_bytes = 65536;  // max_chunk_bytes .. kMaxAssemblerRecordBytes
};

enum class AssemblerStatus : std::uint8_t {
  Ok = 0,
  InvalidConfig,
  AllocationFailed,
  InvalidArgument,
  RecordInProgress,   // begin_record while another record is open
  NoRecord,
  WrongRecord,
  IndexOutOfRange,
  TooManyChunks,      // declared total above max_chunks
  ChunkTooLarge,
  RecordTooLarge,
  Conflict,           // same index, different bytes
  Incomplete,
  BufferTooSmall,
  AlreadyAssembled,  // retained reserved status; closed records return NoRecord
  StaleRecord         // admitted ID cannot be reused or decreased
};

enum class ChunkOutcome : std::uint8_t { None = 0, Accepted, AcceptedCompletes, DuplicateIgnored };

const char* assembler_status_name(AssemblerStatus s) noexcept;

struct AssemblerStats {
  std::uint64_t accepted = 0;
  std::uint64_t duplicates = 0;
  std::uint64_t conflicts = 0;
  std::uint64_t reordered = 0;
  std::uint64_t refused = 0;
  std::uint64_t records_assembled = 0;
  std::uint64_t records_abandoned = 0;
};

class ChunkSequenceAssembler {
 public:
  explicit ChunkSequenceAssembler(const ChunkAssemblerLimits& limits) noexcept;
  ~ChunkSequenceAssembler();
  ChunkSequenceAssembler(const ChunkSequenceAssembler&) = delete;
  ChunkSequenceAssembler& operator=(const ChunkSequenceAssembler&) = delete;

  AssemblerStatus status() const noexcept { return status_; }

  AssemblerStatus begin_record(std::uint64_t record_id, std::uint32_t total_chunks) noexcept;
  AssemblerStatus add_chunk(std::uint64_t record_id, std::uint32_t index, const void* data,
                            std::size_t len, ChunkOutcome* outcome) noexcept;

  bool record_open() const noexcept { return open_; }
  bool complete() const noexcept { return open_ && received_ == total_; }
  std::uint32_t received() const noexcept { return received_; }
  std::uint32_t total() const noexcept { return total_; }
  std::size_t bytes_held() const noexcept { return arena_used_; }

  // Missing indices, ascending, up to cap of them. *count gets the full number.
  AssemblerStatus missing(std::uint32_t* out, std::uint32_t cap, std::uint32_t* count) const noexcept;

  // Writes the record into out when complete. *required gets the record size
  // (also on BufferTooSmall). On Ok the record closes and its space is freed.
  AssemblerStatus assemble(std::uint64_t record_id, void* out, std::size_t cap,
                           std::size_t* required) noexcept;

  // Cancels the open record. Ok also when none is open (idempotent).
  AssemblerStatus abandon() noexcept;

  const AssemblerStats& stats() const noexcept { return stats_; }

 private:
  struct Slot {
    bool present = false;
    std::size_t offset = 0;
    std::size_t length = 0;
  };

  AssemblerStatus refuse(AssemblerStatus s) noexcept;
  void reset_record() noexcept;

  ChunkAssemblerLimits limits_;
  AssemblerStatus status_ = AssemblerStatus::Ok;
  std::uint8_t* arena_ = nullptr;
  Slot* slots_ = nullptr;
  bool open_ = false;
  std::uint64_t record_id_ = 0;
  std::uint64_t last_admitted_id_ = 0;
  std::uint32_t total_ = 0;
  std::uint32_t received_ = 0;
  std::uint32_t highest_index_seen_ = 0;
  bool any_seen_ = false;
  std::size_t arena_used_ = 0;
  AssemblerStats stats_;
};

}  // namespace mmrl_offline
#endif
