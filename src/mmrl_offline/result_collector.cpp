// result_collector.cpp: implementation of result_collector.hpp. C++17.
// Internal offline result records; no I/O or runtime wiring.
#include "mmrl_offline/result_collector.hpp"

#include <new>
#include <system_error>

#include "mmrl_offline/checked_math.hpp"

namespace mmrl_offline {

const char* collector_status_name(CollectorStatus s) noexcept {
  switch (s) {
    case CollectorStatus::Ok: return "Ok";
    case CollectorStatus::InvalidConfig: return "InvalidConfig";
    case CollectorStatus::AllocationFailed: return "AllocationFailed";
    case CollectorStatus::InvalidArgument: return "InvalidArgument";
    case CollectorStatus::Saturated: return "Saturated";
    case CollectorStatus::Closed: return "Closed";
    case CollectorStatus::UnknownTicket: return "UnknownTicket";
    case CollectorStatus::AlreadyResolved: return "AlreadyResolved";
    case CollectorStatus::SystemError: return "SystemError";
    case CollectorStatus::StaleTicket: return "StaleTicket";
  }
  return "?";
}

const char* result_kind_name(ResultKind k) noexcept {
  switch (k) {
    case ResultKind::Pending: return "Pending";
    case ResultKind::Completed: return "Completed";
    case ResultKind::Failed: return "Failed";
    case ResultKind::Cancelled: return "Cancelled";
  }
  return "?";
}

ResultCollector::ResultCollector(std::size_t capacity) noexcept {
  if (capacity == 0 || capacity > kMaxCollectorCapacity) {
    status_ = CollectorStatus::InvalidConfig;
    return;
  }
  ring_ = new (std::nothrow) CollectedResult[capacity];
  if (ring_ == nullptr) {
    status_ = CollectorStatus::AllocationFailed;
    return;
  }
  capacity_ = capacity;
}

ResultCollector::~ResultCollector() { delete[] ring_; }

CollectorStatus ResultCollector::reserve(std::uint64_t submitter_tag, std::uint64_t* ticket) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  if (ticket == nullptr) return CollectorStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (c_.closed) return CollectorStatus::Closed;
    if (c_.pending == capacity_) return CollectorStatus::Saturated;
    if (next_seq_ == ~std::uint64_t{0}) return CollectorStatus::Saturated;  // sequence space spent
    const std::uint64_t seq = next_seq_;
    CollectedResult& r = ring_[seq % capacity_];
    r = CollectedResult{};
    r.sequence = seq;
    r.submitter_tag = submitter_tag;
    ++next_seq_;
    ++c_.pending;
    saturating_increment(&c_.reserved);
    *ticket = seq;
    return CollectorStatus::Ok;
  } catch (const std::system_error&) {
    return CollectorStatus::SystemError;
  }
}

CollectorStatus ResultCollector::resolve(std::uint64_t ticket, ResultKind kind, std::uint64_t value,
                                         std::int32_t error_code) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (ticket == 0 || ticket >= next_seq_) {
      saturating_increment(&c_.unknown_tickets);
      return CollectorStatus::UnknownTicket;
    }
    if (ticket < first_seq_) {
      saturating_increment(&c_.stale_tickets);
      return CollectorStatus::StaleTicket;
    }
    CollectedResult& r = ring_[ticket % capacity_];
    if (r.kind != ResultKind::Pending) {
      saturating_increment(&c_.repeat_resolutions);
      return CollectorStatus::AlreadyResolved;
    }
    r.kind = kind;
    r.value = (kind == ResultKind::Completed) ? value : 0;
    r.error_code = (kind == ResultKind::Failed) ? error_code : 0;
    if (kind == ResultKind::Completed) saturating_increment(&c_.completed);
    else if (kind == ResultKind::Failed) saturating_increment(&c_.failed);
    else saturating_increment(&c_.cancelled);
    return CollectorStatus::Ok;
  } catch (const std::system_error&) {
    return CollectorStatus::SystemError;
  }
}

CollectorStatus ResultCollector::complete(std::uint64_t ticket, std::uint64_t value) noexcept {
  return resolve(ticket, ResultKind::Completed, value, 0);
}
CollectorStatus ResultCollector::fail(std::uint64_t ticket, std::int32_t error_code) noexcept {
  return resolve(ticket, ResultKind::Failed, 0, error_code);
}
CollectorStatus ResultCollector::cancel(std::uint64_t ticket) noexcept {
  return resolve(ticket, ResultKind::Cancelled, 0, 0);
}

CollectorStatus ResultCollector::drain_ready(CollectedResult* out, std::size_t cap, std::size_t* count) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  if (count == nullptr || (out == nullptr && cap != 0)) return CollectorStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    while (n < cap && first_seq_ < next_seq_) {
      CollectedResult& r = ring_[first_seq_ % capacity_];
      if (r.kind == ResultKind::Pending) break;  // the prefix ends here
      out[n++] = r;
      r = CollectedResult{};  // clear retired logical fields, not a secure wipe
      ++first_seq_;
      --c_.pending;
      saturating_increment(&c_.drained);
    }
    *count = n;
    return CollectorStatus::Ok;
  } catch (const std::system_error&) {
    return CollectorStatus::SystemError;
  }
}

void ResultCollector::close() noexcept {
  if (status_ != CollectorStatus::Ok) return;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    c_.closed = true;
  } catch (const std::system_error&) {
  }
}

std::size_t ResultCollector::cancel_all() noexcept {
  if (status_ != CollectorStatus::Ok) return 0;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    for (std::uint64_t s = first_seq_; s < next_seq_; ++s) {
      CollectedResult& r = ring_[s % capacity_];
      if (r.kind != ResultKind::Pending) continue;
      r.kind = ResultKind::Cancelled;
      saturating_increment(&c_.cancelled);
      ++n;
    }
    return n;
  } catch (const std::system_error&) {
    return 0;
  }
}

CollectorCounters ResultCollector::counters() const noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return c_;
  } catch (const std::system_error&) {
    return CollectorCounters{};
  }
}

}  // namespace mmrl_offline
