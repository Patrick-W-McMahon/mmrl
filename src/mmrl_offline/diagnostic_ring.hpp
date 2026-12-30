// diagnostic_ring.hpp: (7) structured diagnostic record ring with capped
// record count and capped text length. C++17. In-memory offline data only.
//
// Contract:
//  - Holds at most `record_capacity` records (1..kMaxDiagRecords). When full,
//    a new record overwrites the oldest; counters().overwritten counts it.
//  - Each record's text is capped at `text_limit` bytes (1..kMaxDiagText).
//    Longer text is cut and the record carries truncated = true. Bytes outside
//    printable ASCII (0x20..0x7E) are stored as '?' and counted, so its text
//    is a NUL-terminated printable string. Treat it as literal data, never
//    as a format string or an instruction; escape it for structured sinks.
//  - Sequence numbers start at first_sequence (>= 1) and increase by one per
//    record. UINT64_MAX is reserved as the exhausted next-sequence sentinel;
//    push() then refuses without wrapping. Refusals count, but do not alter
//    stored records, sequence or other counters.
//  - Reading never removes records. copy_since(seq) returns the records with
//    sequence >= seq, oldest first, and reports how many were already lost.
//  - Not thread safe.
//  - Slot storage is bounded to 4096 * 280 bytes (excluding object/allocator
//    overhead), per ring. No process-wide aggregate accounting is implied.
//  - Callers supply valid readable/writable object ranges as indicated by the
//    signatures; input/output ranges and this ring object must not overlap.
//    No pointer validity or arbitrary alias detection is claimed.
//
// R6 byte-initialization contract (new):
//  - DiagRecord has no implicit padding: `reserved` fills the only gap and a
//    static_assert pins the size. Every byte of a record is therefore a named
//    member.
//  - The constructor zeroes every slot. push() zeroes the whole target slot
//    (all sizeof(DiagRecord) bytes) before it writes the new record, both for
//    a free slot and for an overwritten one, so no byte of an older, longer
//    text survives after the new text's NUL.
//  - clear() zeroes every slot, not only the occupied ones, before it resets
//    the ring. Sequence numbers still keep increasing after clear().
//  - copy_since() copies each record with memcpy from a fully initialized slot,
//    so the caller receives exactly the stored bytes: text after text_len is
//    zero, reserved is zero.
//  - copy_raw_slot() copies any slot, occupied or not, for tests and audits.
//  - The destructor makes a best-effort wipe through a volatile pointer before
//    freeing. This is not guaranteed secure erasure or protection from copies,
//    swap, core dumps or prior storage.
//
// SANITATION IS NOT REDACTION:
//  - Sanitation only replaces bytes outside 0x20..0x7E with '?', so the text is
//    printable. Every printable byte is kept verbatim: tokens, passwords,
//    cookies, signed URLs, e-mail addresses, file paths and user names survive
//    sanitation unchanged, and truncation keeps the leading part of such text.
//  - The ring never inspects meaning. Callers must not push secrets or
//    personal data; if redaction is needed it must happen before push().
//  - Zeroing old slots stops stale bytes from leaking through record tails. It
//    does not remove anything a caller chose to push.
//
// R6 argument checks (new): a severity outside Debug..Error is refused with
// InvalidArgument and changes nothing except counters().refused.
#ifndef MMRL_OFFLINE_DIAGNOSTIC_RING_HPP
#define MMRL_OFFLINE_DIAGNOSTIC_RING_HPP
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace mmrl_offline {

constexpr std::size_t kMaxDiagRecords = 4096;
constexpr std::size_t kMaxDiagText = 256;

enum class DiagSeverity : std::uint8_t { Debug = 0, Info, Warning, Error };

enum class DiagStatus : std::uint8_t {
  Ok = 0,
  InvalidConfig,
  AllocationFailed,
  InvalidArgument,
  SequenceExhausted
};

const char* diag_status_name(DiagStatus s) noexcept;
const char* diag_severity_name(DiagSeverity s) noexcept;
bool diag_severity_valid(DiagSeverity s) noexcept;

struct DiagRecord {
  std::uint64_t sequence = 0;
  DiagSeverity severity = DiagSeverity::Info;
  std::uint8_t reserved[3] = {};  // R6: names the only padding gap; always zero
  std::uint32_t source_id = 0;
  std::int32_t code = 0;
  std::uint16_t text_len = 0;
  bool truncated = false;
  char text[kMaxDiagText + 1] = {};  // always NUL-terminated; zero after text_len
};

static_assert(std::is_trivially_copyable<DiagRecord>::value, "DiagRecord is copied with memcpy");
static_assert(sizeof(DiagRecord) == 8 + 1 + 3 + 4 + 4 + 2 + 1 + (kMaxDiagText + 1),
              "DiagRecord must have no implicit padding, so every byte is a named member");

struct DiagRingConfig {
  std::size_t record_capacity = 64;
  std::size_t text_limit = 96;
  std::uint64_t first_sequence = 1;
};

struct DiagCounters {
  std::uint64_t pushed = 0;
  std::uint64_t overwritten = 0;
  std::uint64_t truncated = 0;
  std::uint64_t sanitized_bytes = 0;
  std::uint64_t refused = 0;
  std::size_t size = 0;
};

class DiagnosticRing {
 public:
  explicit DiagnosticRing(const DiagRingConfig& cfg) noexcept;
  ~DiagnosticRing();
  DiagnosticRing(const DiagnosticRing&) = delete;
  DiagnosticRing& operator=(const DiagnosticRing&) = delete;

  DiagStatus status() const noexcept { return status_; }

  // text may be null only when len == 0; otherwise it addresses len readable
  // bytes (at most text_limit are consumed). *sequence_out (optional) gets
  // the new sequence on success, unchanged on failure.
  // Check order: ring status, severity, text/len, sequence exhaustion.
  DiagStatus push(DiagSeverity severity, std::uint32_t source_id, std::int32_t code, const char* text,
                  std::size_t len, std::uint64_t* sequence_out) noexcept;

  // Oldest first; out addresses cap writable DiagRecord objects (or is null
  // only with cap=0); count is required. Output ranges must be independent.
  // *count gets how many were written; *lost (optional) gets how
  // many records with sequence >= since were already overwritten or cleared.
  DiagStatus copy_since(std::uint64_t since, DiagRecord* out, std::size_t cap, std::size_t* count,
                        std::uint64_t* lost) const noexcept;

  // R6: copies storage slot `slot_index` (0..record_capacity-1) as raw bytes,
  // whether or not it holds a live record. For tests and audits of the
  // zeroing contract. InvalidArgument for a null out or an index out of range.
  DiagStatus copy_raw_slot(std::size_t slot_index, DiagRecord* out) const noexcept;

  std::size_t size() const noexcept { return size_; }
  std::size_t capacity() const noexcept { return status_ == DiagStatus::Ok ? cfg_.record_capacity : 0; }
  std::uint64_t oldest_sequence() const noexcept;  // 0 when empty
  std::uint64_t next_sequence() const noexcept { return next_seq_; }
  const DiagCounters& counters() const noexcept { return c_; }
  void clear() noexcept;  // zeroes every slot; sequence numbers keep increasing

 private:
  DiagRecord* ring_ = nullptr;
  DiagRingConfig cfg_;
  DiagStatus status_ = DiagStatus::Ok;
  std::size_t head_ = 0;  // index of the oldest record
  std::size_t size_ = 0;
  std::uint64_t next_seq_ = 1;
  mutable DiagCounters c_;
};

}  // namespace mmrl_offline
#endif
