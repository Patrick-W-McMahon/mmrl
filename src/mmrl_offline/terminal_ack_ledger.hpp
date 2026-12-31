// terminal_ack_ledger.hpp: R6 revision of the R5 file (preimage SHA-256
// 33f2a21a... in R5_MANIFEST.md). R6 changes are marked R6 below.
// Originally R5 task (7). Exactly-once terminal acknowledgement
// with explicit duplicate, conflicting, stale and unknown outcomes, and an
// explicit cleanup step after which late completions are refused as stale.
// C++17. Internal synthetic numeric records only; no external I/O.
//
// Why (found in exact R4, files unchanged):
//  - ResultCollector now separately identifies stale tickets, while this
//    ledger retains per-job first acknowledgement metadata through cleanup.
//  - R4 run_offline_pipeline promises one terminal call per job, but nothing
//    downstream checks it: a seam that forwards terminals to a coordinator has
//    no record of what it already acknowledged, and a second (or contradicting)
//    terminal would be applied twice.
//  - A completion arriving after the job's state was cleaned up had no defined
//    outcome.
//
// Contract:
//  - expect(job_id) registers a job before any terminal (Accepted, or Duplicate
//    if registered already, Full past kMaxTerminalAckJobs, InvalidArgument for 0).
//  - acknowledge(job_id, kind, value, error_code):
//      first terminal of a registered job          -> Accepted (recorded)
//      same kind/value/error again                  -> Duplicate (ignored)
//      different kind, value or error               -> Conflicting (ignored; first wins)
//      after cleanup(job_id)                        -> AfterCleanup (stale; ignored)
//      job never registered                         -> UnknownJob
//      kind == Pending                              -> NotTerminal
//      kind outside Pending..Cancelled (R6)         -> InvalidArgument (counted in invalid_kind)
//  - R6 check order for acknowledge(), first match wins; only the corresponding counter changes on
//    a refusal: UnknownJob, then AfterCleanup (a cleaned-up job refuses every
//    later call as stale, whatever its kind, so a late Pending or corrupt kind
//    is still reported as stale), then InvalidArgument for a kind outside the
//    enum, then NotTerminal for Pending, then Duplicate / Conflicting, then
//    Accepted. R5 checked Pending before cleanup, so a Pending after cleanup was
//    reported NotTerminal; that was the only order change.
//  - R6 lifetime capacity: a ledger registers at most kMaxTerminalAckJobs (64)
//    ids over its WHOLE life. cleanup() does not free a record and an id can
//    never be registered twice (expect() on a cleaned-up id is Duplicate), so a
//    caller with more jobs than that needs a new ledger. Job IDs are scoped to
//    this ledger instance, not global auth or authority. Cleanup retains the
//    first numeric tuple as a tombstone; no actual external resource is freed.
//  - cleanup(job_id): Accepted once the job is acknowledged; NotAcknowledged
//    before; AfterCleanup if repeated.
//  - Each successfully locked mutation attempt updates exactly one saturating
//    outcome counter. Query calls never increment counters; lock failure
//    returns SystemError for mutations, false/zero/default snapshot for queries.
//    The ledger uses one mutex and fixed storage, with no per-call allocations.
//    Destruction requires quiescence. Output record memory must be valid,
//    independent of ledger storage, and not concurrently accessed by callers.
//  - Kind/value/error are the exact first supplied numeric tuple. No semantic
//    validation of the value/error pair beyond the enum kind is implied.
#ifndef MMRL_OFFLINE_TERMINAL_ACK_LEDGER_HPP
#define MMRL_OFFLINE_TERMINAL_ACK_LEDGER_HPP

#include <cstddef>
#include <cstdint>
#include <mutex>

#include "mmrl_offline/result_collector.hpp"

namespace mmrl_offline {


constexpr std::size_t kMaxTerminalAckJobs = 64;

enum class TerminalAckOutcome : std::uint8_t {
  Accepted = 0,
  Duplicate,
  Conflicting,
  AfterCleanup,
  UnknownJob,
  NotTerminal,
  NotAcknowledged,
  Full,
  InvalidArgument,
  SystemError,
  ProjectionRequired,
  ProjectionNotEnabled,
  SequenceMismatch,
  InvalidProjection
};

const char* terminal_ack_outcome_name(TerminalAckOutcome o) noexcept;

// R6: true only for Pending, Completed, Failed and Cancelled.
bool result_kind_in_range(ResultKind k) noexcept;

struct TerminalAckRecord {
  std::uint32_t job_id = 0;
  bool acknowledged = false;
  bool cleaned_up = false;
  ResultKind kind = ResultKind::Pending;
  std::uint64_t value = 0;
  std::int32_t error_code = 0;
  std::uint64_t collector_sequence = 0; // zero is legacy/unbound
  std::uint64_t collector_attempt = 0; // recorded only from owner-drained result
};

struct TerminalAckCounters {
  std::uint64_t expected = 0;
  std::uint64_t accepted = 0;
  std::uint64_t duplicates = 0;
  std::uint64_t conflicting = 0;
  std::uint64_t after_cleanup = 0;
  std::uint64_t unknown_job = 0;
  std::uint64_t not_terminal = 0;
  std::uint64_t cleanups = 0;
  std::uint64_t early_cleanups = 0;  // cleanup before acknowledgement (refused)
  std::uint64_t invalid_kind = 0;    // R6: kind outside the ResultKind enum
  std::uint64_t duplicate_expect = 0;
  std::uint64_t full_expect = 0;
  std::uint64_t invalid_expect = 0;
  std::uint64_t binding_conflicts = 0;
  std::uint64_t projection_required = 0;
  std::uint64_t projection_not_enabled = 0;
  std::uint64_t sequence_mismatch = 0;
  std::uint64_t invalid_projection = 0;
};

class TerminalAckLedger {
 public:
  TerminalAckOutcome expect(std::uint32_t job_id) noexcept;
  // Opt-in binding for one owner-coordinated collector instance per ledger.
  // sequence must be its already-reserved, nonzero identity, unique in this
  // ledger; repeated identical binding is Duplicate, any mismatch Conflicting.
  // Raw/legacy acknowledgments cannot occupy a bound job's terminal slot.
  TerminalAckOutcome expect_collected(std::uint32_t job_id, std::uint64_t sequence) noexcept;
  // Owner passes an actual result returned by drain_ready (and retains the
  // copy until all explicitly coordinated effects finish). This is a value
  // contract, NOT provenance authentication of arbitrary user-constructed
  // structs, not a cross-object transaction and not a worker-report API.
  // Reject zero/out-of-range tags, zero sequence, noncanonical terminal fields,
  // out-of-range attempts, wrong sequence, or an unbound job. Attempt=0 is
  // valid for a drained legacy collector reservation. Raw semantics for
  // unbound jobs remain unchanged. AfterCleanup wins after valid tag lookup.
  TerminalAckOutcome acknowledge_drained_result(const CollectedResult& result) noexcept;
  TerminalAckOutcome acknowledge(std::uint32_t job_id, ResultKind kind, std::uint64_t value,
                                 std::int32_t error_code) noexcept;
  // Collector-compatible representation. Discards numeric fields unused by
  // ResultCollector (Completed: error; Failed: value; Cancelled: both), then
  // delegates to acknowledge() with its unchanged status precedence and
  // first-tuple ownership. Unknown/invalid/pending are not promoted to a
  // terminal. Choose a raw or canonical representation consistently per job.
  // This does not resolve a collector ticket, release a lease, authenticate
  // a caller or provide a cross-object transaction.
  TerminalAckOutcome acknowledge_collector_result(std::uint32_t job_id, ResultKind kind,
      std::uint64_t value, std::int32_t error_code) noexcept;
  TerminalAckOutcome cleanup(std::uint32_t job_id) noexcept;
  // Copies the record; false on null, unknown job or lock failure, leaving output unchanged.
  bool record(std::uint32_t job_id, TerminalAckRecord* out) const noexcept;
  bool all_acknowledged() const noexcept;  // true for an empty ledger
  std::size_t registered() const noexcept;
  TerminalAckCounters counters() const noexcept;

 private:
  int index_locked(std::uint32_t job_id) const noexcept;
  TerminalAckOutcome expect_impl(std::uint32_t job_id, std::uint64_t sequence, bool bound) noexcept;
  TerminalAckOutcome acknowledge_impl(std::uint32_t job_id, ResultKind kind, std::uint64_t value,
      std::int32_t error_code, const CollectedResult* projection) noexcept;
  TerminalAckRecord jobs_[kMaxTerminalAckJobs];
  std::size_t count_ = 0;
  mutable std::mutex mu_;
  TerminalAckCounters c_;
};

}  // namespace mmrl_offline

#endif
