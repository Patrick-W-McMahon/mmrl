// Bounded in-memory retiring lease metadata; no external resource ownership.
#include "mmrl_offline/retiring_lease_ledger.hpp"

#include <system_error>

#include "mmrl_offline/checked_math.hpp"  // Dot's published checked arithmetic (external target)

namespace mmrl_offline {


const char* retiring_lease_status_name(RetiringLeaseStatus s) noexcept {
  switch (s) {
    case RetiringLeaseStatus::Ok: return "Ok";
    case RetiringLeaseStatus::InvalidConfig: return "InvalidConfig";
    case RetiringLeaseStatus::InvalidArgument: return "InvalidArgument";
    case RetiringLeaseStatus::SlotsBusy: return "SlotsBusy";
    case RetiringLeaseStatus::GenerationsExhausted: return "GenerationsExhausted";
    case RetiringLeaseStatus::BudgetExceeded: return "BudgetExceeded";
    case RetiringLeaseStatus::AlreadyReleased: return "AlreadyReleased";
    case RetiringLeaseStatus::StaleLease: return "StaleLease";
    case RetiringLeaseStatus::NotHeld: return "NotHeld";
    case RetiringLeaseStatus::SystemError: return "SystemError";
  }
  return "?";
}

// ---- RetiringLease ----

void RetiringLease::forget() noexcept {
  ledger_ = nullptr;
  released_ = false;
  provisional_ = false;
  units_ = 0;
  generation_ = 0;
  slot_ = 0;
  owner_tag_ = 0;
}

RetiringLease::~RetiringLease() {
  if (!held()) return;
  if (provisional_) {
    ledger_->rollback_slot(slot_);  // R7: never committed by a destructor
  } else {
    ledger_->release_slot(slot_, generation_, /*from_destructor=*/true);
  }
  released_ = true;
}

RetiringLease::RetiringLease(RetiringLease&& other) noexcept
    : ledger_(other.ledger_),
      slot_(other.slot_),
      generation_(other.generation_),
      units_(other.units_),
      owner_tag_(other.owner_tag_),
      released_(other.released_),
      provisional_(other.provisional_) {
  other.forget();  // the moved-from handle owns nothing and never releases
}

RetiringLeaseStatus RetiringLease::release() noexcept {
  if (ledger_ == nullptr) return RetiringLeaseStatus::NotHeld;
  if (released_) {
    ledger_->note_double_release();
    return RetiringLeaseStatus::AlreadyReleased;
  }
  if (provisional_) return RetiringLeaseStatus::InvalidArgument;  // R7: commit or roll back instead
  const RetiringLeaseStatus s = ledger_->release_slot(slot_, generation_, /*from_destructor=*/false);
  // Ok or StaleLease: this handle must never try again. SystemError: nothing
  // changed, so the handle still holds the slot and may retry.
  if (s != RetiringLeaseStatus::SystemError) released_ = true;
  return s;
}

RetiringLeaseStatus RetiringLease::commit() noexcept {  // R7
  if (!held()) return RetiringLeaseStatus::NotHeld;
  if (!provisional_) return RetiringLeaseStatus::InvalidArgument;
  std::uint32_t committed_generation = 0;
  const RetiringLeaseStatus s = ledger_->commit_slot(slot_, &committed_generation);
  if (s == RetiringLeaseStatus::Ok) {
    generation_ = committed_generation;
    provisional_ = false;
  }
  return s;
}

RetiringLeaseStatus RetiringLease::rollback() noexcept {  // R7
  if (!held()) return RetiringLeaseStatus::NotHeld;
  if (!provisional_) return RetiringLeaseStatus::InvalidArgument;
  const RetiringLeaseStatus s = ledger_->rollback_slot(slot_);
  if (s == RetiringLeaseStatus::Ok) forget();
  return s;
}

// ---- RetiringLeaseLedger ----

RetiringLeaseLedger::RetiringLeaseLedger(const RetiringLedgerConfig& config) noexcept : config_(config) {
  if (config.slots == 0 || config.slots > kMaxRetiringLeaseSlots || config.unit_budget == 0 ||
      config.retire_at_generation == 0) {
    status_ = RetiringLeaseStatus::InvalidConfig;
    return;
  }
  c_.live_slots = config.slots;
}

void RetiringLeaseLedger::note_lock_failure() const noexcept {
  auto observed = lock_failures_.load(std::memory_order_relaxed);
  const auto maximum = (std::numeric_limits<std::uint64_t>::max)();
  for (unsigned tries = 0; tries < 64 && observed != maximum; ++tries) {
    if (lock_failures_.compare_exchange_strong(observed, observed + 1,
                                                std::memory_order_relaxed)) return;
  }
}

void RetiringLeaseLedger::note_double_release() noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    saturating_increment(&c_.double_release_attempts);
  } catch (const std::system_error&) {
    note_lock_failure();
  }
}

RetiringLeaseStatus RetiringLeaseLedger::acquire(std::uint64_t owner_tag, std::uint64_t units,
                                                 RetiringLease* out) noexcept {
  return acquire_impl(owner_tag, units, out, /*provisional=*/false);
}

RetiringLeaseStatus RetiringLeaseLedger::reserve(std::uint64_t owner_tag, std::uint64_t units,
                                                 RetiringLease* out) noexcept {
  return acquire_impl(owner_tag, units, out, /*provisional=*/true);  // R7
}

RetiringLeaseStatus RetiringLeaseLedger::acquire_impl(std::uint64_t owner_tag, std::uint64_t units,
                                                      RetiringLease* out, bool provisional) noexcept {
  if (status_ != RetiringLeaseStatus::Ok) return status_;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    auto refuse = [this](RetiringLeaseStatus s, std::uint64_t* specific) {
      saturating_increment(specific);
      saturating_increment(&c_.refused_acquires);
      return s;
    };
    if (out == nullptr || units == 0 || out->held())
      return refuse(RetiringLeaseStatus::InvalidArgument, &c_.refused_invalid);
    // Capacity first: a permanently exhausted ledger says so whatever the budget.
    std::size_t chosen = config_.slots;
    bool any_live = false;
    for (std::size_t i = 0; i < config_.slots; ++i) {  // lowest free live slot: deterministic
      if (slots_[i].retired) continue;
      any_live = true;
      if (!slots_[i].in_use) {
        chosen = i;
        break;
      }
    }
    if (!any_live)
      return refuse(RetiringLeaseStatus::GenerationsExhausted, &c_.refused_generations_exhausted);
    if (chosen == config_.slots) return refuse(RetiringLeaseStatus::SlotsBusy, &c_.refused_slots_busy);
    // R7: provisional units count against the budget too.
    std::uint64_t held_units = 0;
    std::uint64_t new_total = 0;
    if (!checked_add(c_.units_in_use, c_.provisional_units, &held_units) ||
        !checked_add(held_units, units, &new_total) || new_total > config_.unit_budget)
      return refuse(RetiringLeaseStatus::BudgetExceeded, &c_.refused_budget);

    Slot& s = slots_[chosen];
    s.in_use = true;
    s.provisional = provisional;
    s.units = units;
    s.owner_tag = owner_tag;
    if (provisional) {
      c_.provisional_units += units;  // <= unit_budget (checked above), no overflow
      c_.provisional_outstanding += 1;
      saturating_increment(&c_.provisional_reserved);
    } else {
      c_.units_in_use += units;
      c_.outstanding += 1;
      saturating_increment(&c_.acquired);
    }
    out->ledger_ = this;  // *out holds nothing (checked above)
    out->slot_ = chosen;
    out->generation_ = provisional ? 0u : s.generation;
    out->units_ = units;
    out->owner_tag_ = owner_tag;
    out->released_ = false;
    out->provisional_ = provisional;
    return RetiringLeaseStatus::Ok;
  } catch (const std::system_error&) {
    note_lock_failure();
    return RetiringLeaseStatus::SystemError;
  }
}

bool RetiringLeaseLedger::matches_locked(std::size_t slot, std::uint32_t generation) const noexcept {
  // R7: a provisional slot never matches; its generation was never handed out.
  return status_ == RetiringLeaseStatus::Ok && slot < config_.slots && slots_[slot].in_use && !slots_[slot].provisional &&
         slots_[slot].generation == generation;
}

bool RetiringLeaseLedger::provisional_locked(std::size_t slot) const noexcept {
  return status_ == RetiringLeaseStatus::Ok && slot < config_.slots && slots_[slot].in_use && slots_[slot].provisional;
}

bool RetiringLeaseLedger::slot_matches(std::size_t slot, std::uint32_t generation) const noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return matches_locked(slot, generation);
  } catch (const std::system_error&) {
    note_lock_failure();
    return false;
  }
}

bool RetiringLeaseLedger::slot_retired(std::size_t slot) const noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return status_ == RetiringLeaseStatus::Ok && slot < config_.slots && slots_[slot].retired;
  } catch (const std::system_error&) {
    note_lock_failure();
    return false;
  }
}

RetiringLeaseStatus RetiringLeaseLedger::release_by_id(std::size_t slot, std::uint32_t generation) noexcept {
  if (status_ != RetiringLeaseStatus::Ok) return status_;
  return release_slot(slot, generation, false);
}

RetiringLeaseStatus RetiringLeaseLedger::release_slot(std::size_t slot, std::uint32_t generation,
                                                      bool from_destructor) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return release_slot_locked(slot, generation, from_destructor);
  } catch (const std::system_error&) {
    note_lock_failure();
    return RetiringLeaseStatus::SystemError;
  }
}

RetiringLeaseStatus RetiringLeaseLedger::release_slot_locked(std::size_t slot, std::uint32_t generation,
                                                             bool from_destructor) noexcept {
  if (!matches_locked(slot, generation)) {
    saturating_increment(&c_.stale_release_attempts);
    return RetiringLeaseStatus::StaleLease;
  }
  Slot& s = slots_[slot];
  c_.units_in_use -= s.units;  // cannot underflow: added on acquire or commit
  c_.outstanding -= 1;
  saturating_increment(&c_.released);
  if (from_destructor) saturating_increment(&c_.released_by_destructor);
  s.in_use = false;
  s.units = 0;
  s.owner_tag = 0;
  if (s.generation >= config_.retire_at_generation) {
    s.retired = true;  // never handed out again; generation stays, so no pair can match
    c_.retired_slots += 1;
    c_.live_slots -= 1;
  } else {
    s.generation += 1;  // < retire_at_generation <= UINT32_MAX, so no wrap
  }
  return RetiringLeaseStatus::Ok;
}

RetiringLeaseStatus RetiringLeaseLedger::commit_slot(std::size_t slot, std::uint32_t* generation_out) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!provisional_locked(slot)) {  // unreachable through a RetiringLease handle; defensive
      saturating_increment(&c_.stale_release_attempts);
      return RetiringLeaseStatus::StaleLease;
    }
    Slot& s = slots_[slot];
    s.provisional = false;
    c_.provisional_units -= s.units;  // cannot underflow: added on reserve
    c_.provisional_outstanding -= 1;
    c_.units_in_use += s.units;       // total units unchanged, so still <= unit_budget
    c_.outstanding += 1;
    saturating_increment(&c_.acquired);
    saturating_increment(&c_.provisional_committed);
    *generation_out = s.generation;
    return RetiringLeaseStatus::Ok;
  } catch (const std::system_error&) {
    note_lock_failure();
    return RetiringLeaseStatus::SystemError;
  }
}

RetiringLeaseStatus RetiringLeaseLedger::rollback_slot(std::size_t slot) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (!provisional_locked(slot)) {  // unreachable through a RetiringLease handle; defensive
      saturating_increment(&c_.stale_release_attempts);
      return RetiringLeaseStatus::StaleLease;
    }
    Slot& s = slots_[slot];
    c_.provisional_units -= s.units;
    c_.provisional_outstanding -= 1;
    saturating_increment(&c_.provisional_rolled_back);
    s.in_use = false;
    s.provisional = false;
    s.units = 0;
    s.owner_tag = 0;
    // R7: generation unchanged and no retirement: no pair for this slot's
    // current generation was handed out by the provisional lease.
    return RetiringLeaseStatus::Ok;
  } catch (const std::system_error&) {
    note_lock_failure();
    return RetiringLeaseStatus::SystemError;
  }
}

RetiringLeaseCounters RetiringLeaseLedger::counters() const noexcept {
  RetiringLeaseCounters out;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    out = c_;
  } catch (const std::system_error&) {
    note_lock_failure();
  }
  out.lock_failures = lock_failures_.load();
  return out;
}

}  // namespace mmrl_offline
