// terminal_ack_ledger.cpp: R6 revision of the R5 file (preimage SHA-256
// 89812f1e... in R5_MANIFEST.md). Implementation of terminal_ack_ledger.hpp. C++17.
// Internal synthetic numeric records only; no external I/O.
#include "mmrl_offline/terminal_ack_ledger.hpp"

#include <system_error>

#include "mmrl_offline/checked_math.hpp"

namespace mmrl_offline {


const char* terminal_ack_outcome_name(TerminalAckOutcome o) noexcept {
  switch (o) {
    case TerminalAckOutcome::Accepted: return "Accepted";
    case TerminalAckOutcome::Duplicate: return "Duplicate";
    case TerminalAckOutcome::Conflicting: return "Conflicting";
    case TerminalAckOutcome::AfterCleanup: return "AfterCleanup";
    case TerminalAckOutcome::UnknownJob: return "UnknownJob";
    case TerminalAckOutcome::NotTerminal: return "NotTerminal";
    case TerminalAckOutcome::NotAcknowledged: return "NotAcknowledged";
    case TerminalAckOutcome::Full: return "Full";
    case TerminalAckOutcome::InvalidArgument: return "InvalidArgument";
    case TerminalAckOutcome::SystemError: return "SystemError";
  }
  return "?";
}

bool result_kind_in_range(ResultKind k) noexcept {
  switch (k) {
    case ResultKind::Pending:
    case ResultKind::Completed:
    case ResultKind::Failed:
    case ResultKind::Cancelled:
      return true;
  }
  return false;
}

int TerminalAckLedger::index_locked(std::uint32_t job_id) const noexcept {
  for (std::size_t i = 0; i < count_; ++i)
    if (jobs_[static_cast<std::size_t>(i)].job_id == job_id) return static_cast<int>(i);
  return -1;
}

TerminalAckOutcome TerminalAckLedger::expect(std::uint32_t job_id) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (job_id == 0) {
      saturating_increment(&c_.invalid_expect);
      return TerminalAckOutcome::InvalidArgument;
    }
    if (index_locked(job_id) >= 0) {
      saturating_increment(&c_.duplicate_expect);
      return TerminalAckOutcome::Duplicate;
    }
    if (count_ == kMaxTerminalAckJobs) {
      saturating_increment(&c_.full_expect);
      return TerminalAckOutcome::Full;
    }
    jobs_[count_] = TerminalAckRecord{};
    jobs_[count_].job_id = job_id;
    ++count_;
    saturating_increment(&c_.expected);
    return TerminalAckOutcome::Accepted;
  } catch (const std::system_error&) {
    return TerminalAckOutcome::SystemError;
  }
}

TerminalAckOutcome TerminalAckLedger::acknowledge(std::uint32_t job_id, ResultKind kind, std::uint64_t value,
                                                  std::int32_t error_code) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    const int i = index_locked(job_id);
    if (i < 0) {
      saturating_increment(&c_.unknown_job);
      return TerminalAckOutcome::UnknownJob;
    }
    TerminalAckRecord& r = jobs_[static_cast<std::size_t>(i)];
    if (r.cleaned_up) {  // R6: stale wins over every kind check
      saturating_increment(&c_.after_cleanup);
      return TerminalAckOutcome::AfterCleanup;
    }
    if (!result_kind_in_range(kind)) {  // R6
      saturating_increment(&c_.invalid_kind);
      return TerminalAckOutcome::InvalidArgument;
    }
    if (kind == ResultKind::Pending) {
      saturating_increment(&c_.not_terminal);
      return TerminalAckOutcome::NotTerminal;
    }
    if (r.acknowledged) {
      if (r.kind == kind && r.value == value && r.error_code == error_code) {
        saturating_increment(&c_.duplicates);
        return TerminalAckOutcome::Duplicate;
      }
      saturating_increment(&c_.conflicting);
      return TerminalAckOutcome::Conflicting;
    }
    r.acknowledged = true;
    r.kind = kind;
    r.value = value;
    r.error_code = error_code;
    saturating_increment(&c_.accepted);
    return TerminalAckOutcome::Accepted;
  } catch (const std::system_error&) {
    return TerminalAckOutcome::SystemError;
  }
}

TerminalAckOutcome TerminalAckLedger::acknowledge_collector_result(
    std::uint32_t job_id, ResultKind kind, std::uint64_t value, std::int32_t error_code) noexcept {
  // Match the existing Collector representation without modifying the exact
  // raw acknowledgment contract or acquiring a second object's mutex.
  switch (kind) {
    case ResultKind::Completed: error_code = 0; break;
    case ResultKind::Failed: value = 0; break;
    case ResultKind::Cancelled: value = 0; error_code = 0; break;
    case ResultKind::Pending: break;
  }
  return acknowledge(job_id, kind, value, error_code);
}

TerminalAckOutcome TerminalAckLedger::cleanup(std::uint32_t job_id) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    const int i = index_locked(job_id);
    if (i < 0) {
      saturating_increment(&c_.unknown_job);
      return TerminalAckOutcome::UnknownJob;
    }
    TerminalAckRecord& r = jobs_[static_cast<std::size_t>(i)];
    if (r.cleaned_up) {
      saturating_increment(&c_.after_cleanup);
      return TerminalAckOutcome::AfterCleanup;
    }
    if (!r.acknowledged) {
      saturating_increment(&c_.early_cleanups);
      return TerminalAckOutcome::NotAcknowledged;
    }
    r.cleaned_up = true;
    saturating_increment(&c_.cleanups);
    return TerminalAckOutcome::Accepted;
  } catch (const std::system_error&) {
    return TerminalAckOutcome::SystemError;
  }
}

bool TerminalAckLedger::record(std::uint32_t job_id, TerminalAckRecord* out) const noexcept {
  if (out == nullptr) return false;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    const int i = index_locked(job_id);
    if (i < 0) return false;
    *out = jobs_[static_cast<std::size_t>(i)];
    return true;
  } catch (const std::system_error&) {
    return false;
  }
}

bool TerminalAckLedger::all_acknowledged() const noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    for (std::size_t i = 0; i < count_; ++i)
      if (!jobs_[static_cast<std::size_t>(i)].acknowledged) return false;
    return true;
  } catch (const std::system_error&) {
    return false;
  }
}

std::size_t TerminalAckLedger::registered() const noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return count_;
  } catch (const std::system_error&) {
    return 0;
  }
}

TerminalAckCounters TerminalAckLedger::counters() const noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return c_;
  } catch (const std::system_error&) {
    return TerminalAckCounters{};
  }
}

}  // namespace mmrl_offline
