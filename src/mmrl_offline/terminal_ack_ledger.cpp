// terminal_ack_ledger.cpp: R6 revision of the R5 file (preimage SHA-256
// 89812f1e... in R5_MANIFEST.md). Implementation of terminal_ack_ledger.hpp. C++17.
// Internal synthetic numeric records only; no external I/O.
#include "mmrl_offline/terminal_ack_ledger.hpp"

#include <system_error>
#include <limits>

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
    case TerminalAckOutcome::ProjectionRequired: return "ProjectionRequired";
    case TerminalAckOutcome::ProjectionNotEnabled: return "ProjectionNotEnabled";
    case TerminalAckOutcome::SequenceMismatch: return "SequenceMismatch";
    case TerminalAckOutcome::InvalidProjection: return "InvalidProjection";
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
  return expect_impl(job_id, 0, false);
}
TerminalAckOutcome TerminalAckLedger::expect_collected(std::uint32_t job_id, std::uint64_t sequence) noexcept {
  return expect_impl(job_id, sequence, true);
}
TerminalAckOutcome TerminalAckLedger::expect_impl(std::uint32_t job_id, std::uint64_t sequence, bool bound) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (job_id == 0 || (bound && sequence == 0)) {
      saturating_increment(&c_.invalid_expect);
      return TerminalAckOutcome::InvalidArgument;
    }
    const int existing = index_locked(job_id);
    if (existing >= 0) {
      if (bound && jobs_[static_cast<std::size_t>(existing)].collector_sequence != sequence) {
        saturating_increment(&c_.binding_conflicts);
        return TerminalAckOutcome::Conflicting;
      }
      saturating_increment(&c_.duplicate_expect);
      return TerminalAckOutcome::Duplicate;
    }
    if (bound) {
      for (std::size_t i = 0; i < count_; ++i) {
        if (jobs_[i].collector_sequence == sequence) {
          saturating_increment(&c_.binding_conflicts);
          return TerminalAckOutcome::Conflicting;
        }
      }
    }
    if (count_ == kMaxTerminalAckJobs) {
      saturating_increment(&c_.full_expect);
      return TerminalAckOutcome::Full;
    }
    jobs_[count_] = TerminalAckRecord{};
    jobs_[count_].job_id = job_id;
    jobs_[count_].collector_sequence = sequence;
    ++count_;
    saturating_increment(&c_.expected);
    return TerminalAckOutcome::Accepted;
  } catch (const std::system_error&) {
    return TerminalAckOutcome::SystemError;
  }
}

TerminalAckOutcome TerminalAckLedger::acknowledge(std::uint32_t job_id, ResultKind kind, std::uint64_t value,
                                                  std::int32_t error_code) noexcept {
  return acknowledge_impl(job_id, kind, value, error_code, nullptr);
}
TerminalAckOutcome TerminalAckLedger::acknowledge_drained_result(const CollectedResult& result) noexcept {
  if (result.submitter_tag == 0 || result.submitter_tag > (std::numeric_limits<std::uint32_t>::max)()) {
    try {
      std::lock_guard<std::mutex> lock(mu_);
      saturating_increment(&c_.invalid_projection);
      return TerminalAckOutcome::InvalidProjection;
    } catch (const std::system_error&) {
      return TerminalAckOutcome::SystemError;
    }
  }
  return acknowledge_impl(static_cast<std::uint32_t>(result.submitter_tag), result.kind,
      result.value, result.error_code, &result);
}
TerminalAckOutcome TerminalAckLedger::acknowledge_impl(std::uint32_t job_id, ResultKind kind,
    std::uint64_t value, std::int32_t error_code, const CollectedResult* projection) noexcept {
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
    if (r.collector_sequence != 0 && projection == nullptr) {
      saturating_increment(&c_.projection_required);
      return TerminalAckOutcome::ProjectionRequired;
    }
    if (r.collector_sequence == 0 && projection != nullptr) {
      saturating_increment(&c_.projection_not_enabled);
      return TerminalAckOutcome::ProjectionNotEnabled;
    }
    if (projection != nullptr) {
      if (projection->sequence != r.collector_sequence) {
        saturating_increment(&c_.sequence_mismatch);
        return TerminalAckOutcome::SequenceMismatch;
      }
      const bool canonical = projection->attempt <= kMaxCollectorAttempts &&
          ((kind == ResultKind::Completed && error_code == 0) ||
           (kind == ResultKind::Failed && value == 0) ||
           (kind == ResultKind::Cancelled && value == 0 && error_code == 0));
      if (!canonical) {
        saturating_increment(&c_.invalid_projection);
        return TerminalAckOutcome::InvalidProjection;
      }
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
      if (r.kind == kind && r.value == value && r.error_code == error_code &&
          (projection == nullptr || r.collector_attempt == projection->attempt)) {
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
    if (projection != nullptr) r.collector_attempt = projection->attempt;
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
