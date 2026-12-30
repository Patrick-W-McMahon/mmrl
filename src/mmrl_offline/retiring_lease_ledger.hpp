// Bounded in-memory retiring lease metadata. Adapted from Duet's R7 source,
// independently scoped; no external resources, callbacks, transport or runtime.
// C++17. Ledger must outlive all handles, including released handles; no
// concurrent operation on the same handle (move/destruction/queries included).
// Distinct handles and ledger queries are synchronized by the ledger mutex.
// Slot/generation pairs are instance-local identities, not authority tokens.
// A provisional reservation holds budget and a slot but reveals no generation.
// Rollback frees it without consuming a generation; commit exposes the current
// generation. A committed release advances without wrapping, or retires a slot.
// On lock failure explicit release/rollback/commit retain the handle for retry.
// Destructors are best-effort; a failed lock leaves the metadata hold outstanding.
// No move assignment: release/rollback first, then reuse a non-held output or
// move-construct a fresh handle. Read-only bool queries fail closed on lock
// errors; counters() returns its default snapshot plus lock failures if it
// cannot lock. Counters saturate; arithmetic identities only hold pre-saturation.
// Lock failure counting is best-effort, with at most 64 CAS attempts.
#ifndef MMRL_OFFLINE_RETIRING_LEASE_LEDGER_HPP
#define MMRL_OFFLINE_RETIRING_LEASE_LEDGER_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>

namespace mmrl_offline {

constexpr std::size_t kMaxRetiringLeaseSlots = 64;
constexpr std::uint32_t kDefaultRetireAtGeneration = (std::numeric_limits<std::uint32_t>::max)();

enum class RetiringLeaseStatus : std::uint8_t {
  Ok = 0,
  InvalidConfig,
  InvalidArgument,
  SlotsBusy,             // every live slot is in use; a release frees one
  GenerationsExhausted,  // every slot is retired; permanent
  BudgetExceeded,
  AlreadyReleased,
  StaleLease,
  NotHeld,
  SystemError
};

const char* retiring_lease_status_name(RetiringLeaseStatus s) noexcept;

struct RetiringLedgerConfig {
  std::size_t slots = 1;                                            // 1..kMaxRetiringLeaseSlots
  std::uint64_t unit_budget = 1;                                    // >= 1
  std::uint32_t retire_at_generation = kDefaultRetireAtGeneration;  // >= 1
};

struct RetiringLeaseCounters {
  std::uint64_t acquired = 0;  // acquire() successes plus commit() successes
  std::uint64_t released = 0;
  std::uint64_t released_by_destructor = 0;
  std::uint64_t double_release_attempts = 0;
  std::uint64_t stale_release_attempts = 0;
  std::uint64_t refused_acquires = 0;  // sum of the four refusal counters below (acquire and reserve)
  std::uint64_t refused_invalid = 0;
  std::uint64_t refused_slots_busy = 0;
  std::uint64_t refused_generations_exhausted = 0;
  std::uint64_t refused_budget = 0;
  std::uint64_t lock_failures = 0;
  std::size_t retired_slots = 0;
  std::size_t live_slots = 0;    // slots not retired
  std::size_t outstanding = 0;   // committed leases held now
  std::uint64_t units_in_use = 0;  // units of committed leases
  // R7 (appended): two-phase leases.
  std::uint64_t provisional_reserved = 0;     // reserve() successes
  std::uint64_t provisional_committed = 0;    // commit() successes
  std::uint64_t provisional_rolled_back = 0;  // rollback() successes, destructor included
  std::size_t provisional_outstanding = 0;    // provisional leases held now
  std::uint64_t provisional_units = 0;        // units of provisional leases held now
};

class RetiringLeaseLedger;

class RetiringLease {
 public:
  RetiringLease() noexcept = default;
  ~RetiringLease();
  RetiringLease(const RetiringLease&) = delete;
  RetiringLease& operator=(const RetiringLease&) = delete;
  RetiringLease(RetiringLease&& other) noexcept;
  RetiringLease& operator=(RetiringLease&&) = delete;

  // Local handle state only: release_by_id may have invalidated a committed
  // slot without clearing this handle. A stale handle remains locally held
  // until explicit stale release or destruction. Provisional handles are held.
  bool held() const noexcept { return ledger_ != nullptr && !released_; }
  bool provisional() const noexcept { return held() && provisional_; }  // R7
  std::uint64_t units() const noexcept { return units_; }
  std::uint64_t owner_tag() const noexcept { return owner_tag_; }
  std::size_t slot() const noexcept { return slot_; }
  std::uint32_t generation() const noexcept { return provisional_ ? 0u : generation_; }  // R7: 0 while provisional
  RetiringLeaseStatus release() noexcept;
  // R7. commit(): Ok, NotHeld (empty or released handle), InvalidArgument (not
  // provisional), SystemError (nothing changed; may retry).
  RetiringLeaseStatus commit() noexcept;
  // R7. rollback(): Ok (the handle is then empty), NotHeld, InvalidArgument
  // (not provisional), SystemError (nothing changed; may retry).
  RetiringLeaseStatus rollback() noexcept;

 private:
  friend class RetiringLeaseLedger;
  void forget() noexcept;
  RetiringLeaseLedger* ledger_ = nullptr;
  std::size_t slot_ = 0;
  std::uint32_t generation_ = 0;
  std::uint64_t units_ = 0;
  std::uint64_t owner_tag_ = 0;
  bool released_ = false;
  bool provisional_ = false;  // R7
};

class RetiringLeaseLedger {
 public:
  explicit RetiringLeaseLedger(const RetiringLedgerConfig& config) noexcept;
  RetiringLeaseLedger(const RetiringLeaseLedger&) = delete;
  RetiringLeaseLedger& operator=(const RetiringLeaseLedger&) = delete;

  RetiringLeaseStatus status() const noexcept { return status_; }
  RetiringLeaseStatus acquire(std::uint64_t owner_tag, std::uint64_t units, RetiringLease* out) noexcept;
  // R7: provisional acquire; see the header comment.
  RetiringLeaseStatus reserve(std::uint64_t owner_tag, std::uint64_t units, RetiringLease* out) noexcept;
  RetiringLeaseStatus release_by_id(std::size_t slot, std::uint32_t generation) noexcept;
  bool slot_matches(std::size_t slot, std::uint32_t generation) const noexcept;
  bool slot_retired(std::size_t slot) const noexcept;
  RetiringLeaseCounters counters() const noexcept;

 private:
  friend class RetiringLease;
  struct Slot {
    bool in_use = false;
    bool provisional = false;  // R7: in_use and not yet committed
    bool retired = false;
    std::uint32_t generation = 1;
    std::uint64_t units = 0;
    std::uint64_t owner_tag = 0;
  };
  RetiringLeaseStatus acquire_impl(std::uint64_t owner_tag, std::uint64_t units, RetiringLease* out,
                                   bool provisional) noexcept;
  RetiringLeaseStatus release_slot(std::size_t slot, std::uint32_t generation, bool from_destructor) noexcept;
  RetiringLeaseStatus release_slot_locked(std::size_t slot, std::uint32_t generation,
                                          bool from_destructor) noexcept;
  RetiringLeaseStatus commit_slot(std::size_t slot, std::uint32_t* generation_out) noexcept;   // R7
  RetiringLeaseStatus rollback_slot(std::size_t slot) noexcept;                                // R7
  bool matches_locked(std::size_t slot, std::uint32_t generation) const noexcept;
  bool provisional_locked(std::size_t slot) const noexcept;  // R7
  void note_double_release() noexcept;
  void note_lock_failure() const noexcept;

  Slot slots_[kMaxRetiringLeaseSlots];
  RetiringLedgerConfig config_;
  RetiringLeaseStatus status_ = RetiringLeaseStatus::Ok;
  mutable std::mutex mu_;
  RetiringLeaseCounters c_;
  mutable std::atomic<std::uint64_t> lock_failures_{0};
};

}  // namespace mmrl_offline

#endif
