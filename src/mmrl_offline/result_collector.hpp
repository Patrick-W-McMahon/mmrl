// result_collector.hpp: (6) deterministic thread-safe result collector with
// stable submission order and explicit failure and cancellation. C++17.
// Internal offline result records; no I/O or runtime wiring.
//
// Contract:
//  - reserve() hands out tickets with strictly increasing sequence numbers;
//    the sequence is the submission order.
//  - Each ticket is resolved exactly once, by complete(), fail() or cancel().
//    A second resolution is AlreadyResolved and changes nothing.
//  - drain_ready() emits results in submission order and only the contiguous
//    resolved prefix, so the output order never depends on which worker
//    finished first. Unresolved tickets hold back everything after them.
//  - At most `capacity` tickets may be reserved and not yet drained
//    (Saturated otherwise). Nonzero previously issued and drained tickets
//    are StaleTicket; zero or never issued are UnknownTicket. Ticket numbers
//    are scoped to the originating collector, not global credentials or IDs.
//  - Sequence exhaustion refuses new reservations without wrapping. Draining
//    copies a result and clears the retired slot's logical fields.
//  - close() refuses new reservations; cancel_all() resolves every pending
//    ticket as Cancelled. Both are idempotent.
//  - Thread safe: all state is behind one mutex. No call allocates after
//    construction and none throws. Caller-provided output ranges must be valid
//    for the requested writes, mutually disjoint and disjoint from collector
//    internals. Only the collector's state is synchronized; callers must not
//    access shared output memory concurrently. Destructor requires quiescence.
//  - Opt-in attempt-aware reservation issues (sequence, attempt=1). Retry
//    requires the exact current pending attempt, advances it atomically
//    under this same mutex, and consumes one admitted attempt. Attempt-aware
//    records refuse legacy scalar reports; stale/future attempts never resolve
//    the job. Owner cancel_all() intentionally settles all pending records.
//    Close refuses new submissions but does not prohibit retries of existing
//    pending records. Attempt tokens are scoped metadata, not authorization.
//    Queue admission/retry scheduling and cross-object transactions are left
//    to the caller; a refused queue push never rolls an ordinal back.
//  - Counters are saturating totals (except current pending/closed state).
//    Lock failure is reported as SystemError for status operations; close may
//    do nothing, cancel_all may return zero, and counters uses its documented
//    fallback. status() is immutable construction status, not a lock query.
#ifndef MMRL_OFFLINE_RESULT_COLLECTOR_HPP
#define MMRL_OFFLINE_RESULT_COLLECTOR_HPP
#include "mmrl_offline/attempt_ticket.hpp"
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace mmrl_offline {

constexpr std::size_t kMaxCollectorCapacity = 1024;
constexpr std::uint32_t kMaxCollectorAttempts = 64;

enum class CollectorStatus : std::uint8_t {
  Ok = 0,
  InvalidConfig,
  AllocationFailed,
  InvalidArgument,
  Saturated,
  Closed,
  UnknownTicket,
  AlreadyResolved,
  SystemError,
  StaleTicket, // appended to retain earlier status values
  AttemptRequired,    // scalar report on an opted-in record
  AttemptNotEnabled,  // attempted report on a legacy scalar record
  StaleAttempt,       // earlier nonzero ordinal within an undiscarded record
  UnknownAttempt,     // later ordinal never yet issued for that record
  AttemptsExhausted
};

enum class ResultKind : std::uint8_t { Pending = 0, Completed, Failed, Cancelled };

const char* collector_status_name(CollectorStatus s) noexcept;
const char* result_kind_name(ResultKind k) noexcept;

struct CollectedResult {
  std::uint64_t sequence = 0;
  std::uint64_t submitter_tag = 0;
  ResultKind kind = ResultKind::Pending;
  std::uint64_t value = 0;       // Completed
  std::int32_t error_code = 0;   // Failed
  std::uint64_t attempt = 0;    // exact terminal attempt; 0 for legacy reservation
};

struct CollectorCounters {
  std::uint64_t reserved = 0;
  std::uint64_t completed = 0;
  std::uint64_t failed = 0;
  std::uint64_t cancelled = 0;
  std::uint64_t drained = 0;
  std::uint64_t repeat_resolutions = 0;
  std::uint64_t unknown_tickets = 0;
  std::uint64_t stale_tickets = 0;
  std::size_t pending = 0;  // reserved and not yet drained
  bool closed = false;
  std::uint64_t retries = 0;
  std::uint64_t attempt_required = 0;
  std::uint64_t attempt_not_enabled = 0;
  std::uint64_t stale_attempts = 0;
  std::uint64_t unknown_attempts = 0;
  std::uint64_t attempts_exhausted = 0;
  std::uint64_t retry_terminal = 0;
};

class ResultCollector {
 public:
  explicit ResultCollector(std::size_t capacity) noexcept;
  ~ResultCollector();
  ResultCollector(const ResultCollector&) = delete;
  ResultCollector& operator=(const ResultCollector&) = delete;

  CollectorStatus status() const noexcept { return status_; }

  CollectorStatus reserve(std::uint64_t submitter_tag, std::uint64_t* ticket) noexcept;
  CollectorStatus complete(std::uint64_t ticket, std::uint64_t value) noexcept;
  CollectorStatus fail(std::uint64_t ticket, std::int32_t error_code) noexcept;
  CollectorStatus cancel(std::uint64_t ticket) noexcept;
  // New independent opt-in contract. max_attempts includes the first try,
  // from 1 through kMaxCollectorAttempts. No output is changed on refusal.
  CollectorStatus reserve_attempt(std::uint64_t submitter_tag, std::uint32_t max_attempts,
                                  QueueTicket* out) noexcept;
  CollectorStatus retry_attempt(QueueTicket current, QueueTicket* next) noexcept;
  CollectorStatus complete_attempt(QueueTicket ticket, std::uint64_t value) noexcept;
  CollectorStatus fail_attempt(QueueTicket ticket, std::int32_t error_code) noexcept;
  CollectorStatus cancel_attempt(QueueTicket ticket) noexcept;


  // Copies up to cap results of the resolved prefix into out and removes
  // them. *count gets how many were written.
  CollectorStatus drain_ready(CollectedResult* out, std::size_t cap, std::size_t* count) noexcept;

  void close() noexcept;  // lock failure leaves state unchanged
  std::size_t cancel_all() noexcept;  // returns resolved count; zero on lock failure

  CollectorCounters counters() const noexcept;  // default snapshot on lock failure

 private:
  struct Slot {
    CollectedResult result;
    std::uint32_t max_attempts = 0;
  };
  CollectorStatus reserve_record(std::uint64_t submitter_tag, std::uint32_t max_attempts,
                                 QueueTicket* out) noexcept;
  // Caller holds mu_. Preserves ticket, attempt, then terminal precedence.
  CollectorStatus pending_locked(QueueTicket ticket, bool attempted, bool retrying, Slot** out) noexcept;
  CollectorStatus resolve(QueueTicket ticket, bool attempted, ResultKind kind,
                          std::uint64_t value, std::int32_t error_code) noexcept;

  Slot* ring_ = nullptr;
  std::size_t capacity_ = 0;
  CollectorStatus status_ = CollectorStatus::Ok;
  mutable std::mutex mu_;
  std::uint64_t first_seq_ = 1;  // oldest ticket not yet drained
  std::uint64_t next_seq_ = 1;   // next ticket to hand out; tickets start at 1
  CollectorCounters c_;
};

}  // namespace mmrl_offline
#endif
