#include "mmrl_offline/cancellable_ticket_queue.hpp"
#include <system_error>

namespace mmrl_offline {
namespace {
bool valid(QueueTicket ticket) noexcept { return ticket.sequence != 0 && ticket.attempt != 0; }
// Construct and destroy while the same queue mutex is held, including after
// predicate wait reacquires its lock. Counter merely supports diagnostics.
struct WaitCounter {
  explicit WaitCounter(std::size_t& value) noexcept : value_(value) { ++value_; }
  ~WaitCounter() { --value_; }
  std::size_t& value_;
};
}  // namespace

CancellableTicketQueue::CancellableTicketQueue(std::size_t capacity)
    : capacity_(capacity),
      status_(capacity > 0 && capacity <= kMaxTicketQueueCapacity ? QueueStatus::Ok
                                                               : QueueStatus::InvalidConfig) {}

QueueStatus CancellableTicketQueue::push_locked(QueueTicket t) noexcept {
  if (data_.state == QueueState::Cancelled) return QueueStatus::Cancelled;
  if (data_.state == QueueState::Closed) return QueueStatus::Closed;
  if (data_.size == capacity_) return QueueStatus::WouldBlock;
  ring_[(head_ + data_.size) % capacity_] = t;
  ++data_.size;
  change_.notify_all(); // push-transition
  return QueueStatus::Ok;
}
void CancellableTicketQueue::remove_locked(QueueTicket* out) noexcept {
  *out = ring_[head_];
  ring_[head_] = {};
  head_ = (head_ + 1) % capacity_;
  --data_.size;
}
QueueStatus CancellableTicketQueue::pop_locked(QueueTicket* out) noexcept {
  if (data_.state == QueueState::Cancelled) return QueueStatus::Cancelled;
  if (data_.size == 0)
    return data_.state == QueueState::Closed ? QueueStatus::Closed : QueueStatus::WouldBlock;
  remove_locked(out);
  change_.notify_all(); // pop-transition
  return QueueStatus::Ok;
}
QueueStatus CancellableTicketQueue::try_push(QueueTicket t) noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  if (!valid(t)) return QueueStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return push_locked(t);
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::try_pop(QueueTicket* out) noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  if (!out) return QueueStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    return pop_locked(out);
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::push_until(QueueTicket t, Clock::time_point deadline) noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  if (!valid(t) || deadline == Clock::time_point::max()) return QueueStatus::InvalidArgument;
  try {
    std::unique_lock<std::mutex> lock(mu_);
    if (data_.state == QueueState::Open && data_.size == capacity_) {
      WaitCounter waiting(data_.waiting_push);
      if (!change_.wait_until(lock, deadline, [&] {
            return data_.state != QueueState::Open || data_.size < capacity_;
          })) return QueueStatus::Timeout;
    }
    return push_locked(t);
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::pop_until(QueueTicket* out, Clock::time_point deadline) noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  if (!out || deadline == Clock::time_point::max()) return QueueStatus::InvalidArgument;
  try {
    std::unique_lock<std::mutex> lock(mu_);
    if (data_.state == QueueState::Open && data_.size == 0) {
      WaitCounter waiting(data_.waiting_pop);
      if (!change_.wait_until(lock, deadline, [&] {
            return data_.state != QueueState::Open || data_.size != 0;
          })) return QueueStatus::Timeout;
    }
    return pop_locked(out);
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::close() noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (data_.state == QueueState::Open) data_.state = QueueState::Closed;
    change_.notify_all(); // close-transition
    return QueueStatus::Ok;
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::cancel() noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    data_.state = QueueState::Cancelled;
    change_.notify_all(); // cancel-transition
    return QueueStatus::Ok;
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::take_cancelled(QueueTicket* out) noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  if (!out) return QueueStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    if (data_.state != QueueState::Cancelled) return QueueStatus::InvalidState;
    if (data_.size == 0) return QueueStatus::WouldBlock;
    remove_locked(out);
    return QueueStatus::Ok;
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
QueueStatus CancellableTicketQueue::snapshot(QueueSnapshot* out) const noexcept {
  if (status_ != QueueStatus::Ok) return status_;
  if (!out) return QueueStatus::InvalidArgument;
  try {
    std::lock_guard<std::mutex> lock(mu_);
    *out = data_;
    return QueueStatus::Ok;
  } catch (const std::system_error&) { return QueueStatus::SystemError; }
}
}  // namespace mmrl_offline
