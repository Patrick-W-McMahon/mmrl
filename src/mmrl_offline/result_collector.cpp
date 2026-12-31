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
    case CollectorStatus::AttemptRequired: return "AttemptRequired";
    case CollectorStatus::AttemptNotEnabled: return "AttemptNotEnabled";
    case CollectorStatus::StaleAttempt: return "StaleAttempt";
    case CollectorStatus::UnknownAttempt: return "UnknownAttempt";
    case CollectorStatus::AttemptsExhausted: return "AttemptsExhausted";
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
  ring_ = new (std::nothrow) Slot[capacity];
  if (ring_ == nullptr) {
    status_ = CollectorStatus::AllocationFailed;
    return;
  }
  capacity_ = capacity;
}

ResultCollector::~ResultCollector() { delete[] ring_; }

CollectorStatus ResultCollector::reserve(std::uint64_t submitter_tag, std::uint64_t* ticket) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  if (!ticket) return CollectorStatus::InvalidArgument;
  QueueTicket result;
  const auto admitted=reserve_record(submitter_tag,0,&result);
  if(admitted==CollectorStatus::Ok)*ticket=result.sequence;
  return admitted;
}

CollectorStatus ResultCollector::reserve_attempt(std::uint64_t submitter_tag, std::uint32_t max_attempts,
                                                  QueueTicket* out) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  if (!out || max_attempts==0 || max_attempts>kMaxCollectorAttempts) return CollectorStatus::InvalidArgument;
  return reserve_record(submitter_tag,max_attempts,out);
}

CollectorStatus ResultCollector::reserve_record(std::uint64_t submitter_tag, std::uint32_t max_attempts,
                                                 QueueTicket* out) noexcept {
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (c_.closed) return CollectorStatus::Closed;
    if (c_.pending == capacity_) return CollectorStatus::Saturated;
    if (next_seq_ == ~std::uint64_t{0}) return CollectorStatus::Saturated;
    const std::uint64_t seq = next_seq_;
    Slot& slot = ring_[seq % capacity_];
    slot = Slot{};
    slot.result.sequence = seq;
    slot.result.submitter_tag = submitter_tag;
    slot.result.attempt = max_attempts ? 1 : 0;
    slot.max_attempts = max_attempts;
    ++next_seq_;
    ++c_.pending;
    saturating_increment(&c_.reserved);
    *out = QueueTicket{seq,slot.result.attempt};
    return CollectorStatus::Ok;
  } catch (const std::system_error&) {
    return CollectorStatus::SystemError;
  }
}

CollectorStatus ResultCollector::pending_locked(QueueTicket ticket, bool attempted, bool retrying, Slot** out) noexcept {
  if (ticket.sequence == 0 || ticket.sequence >= next_seq_) {
    saturating_increment(&c_.unknown_tickets);
    return CollectorStatus::UnknownTicket;
  }
  if (ticket.sequence < first_seq_) {
    saturating_increment(&c_.stale_tickets);
    return CollectorStatus::StaleTicket;
  }
  Slot& slot = ring_[ticket.sequence % capacity_];
  if(slot.max_attempts && !attempted) {
    saturating_increment(&c_.attempt_required);
    return CollectorStatus::AttemptRequired;
  }
  if(!slot.max_attempts && attempted) {
    saturating_increment(&c_.attempt_not_enabled);
    return CollectorStatus::AttemptNotEnabled;
  }
  if(attempted && ticket.attempt < slot.result.attempt) {
    saturating_increment(&c_.stale_attempts);
    return CollectorStatus::StaleAttempt;
  }
  if(attempted && ticket.attempt > slot.result.attempt) {
    saturating_increment(&c_.unknown_attempts);
    return CollectorStatus::UnknownAttempt;
  }
  if(slot.result.kind != ResultKind::Pending) {
    if(retrying)saturating_increment(&c_.retry_terminal);
    else saturating_increment(&c_.repeat_resolutions);
    return CollectorStatus::AlreadyResolved;
  }
  *out=&slot;
  return CollectorStatus::Ok;
}

CollectorStatus ResultCollector::retry_attempt(QueueTicket current, QueueTicket* next) noexcept {
  if(status_!=CollectorStatus::Ok)return status_;
  if(!next||current.attempt==0)return CollectorStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    Slot* slot=nullptr;
    const auto admitted=pending_locked(current,true,true,&slot);
    if(admitted!=CollectorStatus::Ok)return admitted;
    if(slot->result.attempt>=slot->max_attempts) {
      saturating_increment(&c_.attempts_exhausted);
      return CollectorStatus::AttemptsExhausted;
    }
    ++slot->result.attempt; // bounded by the admitted policy, never wraps
    saturating_increment(&c_.retries);
    *next={current.sequence,slot->result.attempt};
    return CollectorStatus::Ok;
  } catch(const std::system_error&) {return CollectorStatus::SystemError;}
}

CollectorStatus ResultCollector::resolve(QueueTicket ticket, bool attempted, ResultKind kind,
                                         std::uint64_t value, std::int32_t error_code) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  if (attempted && ticket.attempt==0) return CollectorStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    Slot* slot=nullptr;
    const auto admitted=pending_locked(ticket,attempted,false,&slot);
    if(admitted!=CollectorStatus::Ok)return admitted;
    CollectedResult& r=slot->result;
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
  return resolve({ticket,0},false,ResultKind::Completed,value,0);
}
CollectorStatus ResultCollector::fail(std::uint64_t ticket, std::int32_t error_code) noexcept {
  return resolve({ticket,0},false,ResultKind::Failed,0,error_code);
}
CollectorStatus ResultCollector::cancel(std::uint64_t ticket) noexcept {
  return resolve({ticket,0},false,ResultKind::Cancelled,0,0);
}
CollectorStatus ResultCollector::complete_attempt(QueueTicket ticket,std::uint64_t value) noexcept {
  return resolve(ticket,true,ResultKind::Completed,value,0);
}
CollectorStatus ResultCollector::fail_attempt(QueueTicket ticket,std::int32_t error_code) noexcept {
  return resolve(ticket,true,ResultKind::Failed,0,error_code);
}
CollectorStatus ResultCollector::cancel_attempt(QueueTicket ticket) noexcept {
  return resolve(ticket,true,ResultKind::Cancelled,0,0);
}

CollectorStatus ResultCollector::drain_ready(CollectedResult* out, std::size_t cap, std::size_t* count) noexcept {
  if (status_ != CollectorStatus::Ok) return status_;
  if (count == nullptr || (out == nullptr && cap != 0)) return CollectorStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    std::size_t n = 0;
    while (n < cap && first_seq_ < next_seq_) {
      Slot& slot = ring_[first_seq_ % capacity_];
      if (slot.result.kind == ResultKind::Pending) break;  // the prefix ends here
      out[n++] = slot.result;
      slot = Slot{}; // clear all retired logical fields, not a secure wipe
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
      CollectedResult& r = ring_[s % capacity_].result;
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
