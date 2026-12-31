// Bounded C++17 offline metadata queue. No workers, callbacks, media/data I/O,
// or transport. One mutex protects both wait predicates and all transitions.
// Owner must join all users before destruction. Tickets are instance-local
// metadata; queue does not validate uniqueness or claim completion authority.
#ifndef MMRL_OFFLINE_CANCELLABLE_TICKET_QUEUE_HPP
#define MMRL_OFFLINE_CANCELLABLE_TICKET_QUEUE_HPP
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace mmrl_offline {

constexpr std::size_t kMaxTicketQueueCapacity = 256;

struct QueueTicket {
  std::uint64_t sequence = 0;
  std::uint64_t attempt = 0;
};

enum class QueueStatus : std::uint8_t {
  Ok, InvalidConfig, InvalidArgument, WouldBlock, Timeout, Closed, Cancelled,
  InvalidState, SystemError
};
enum class QueueState : std::uint8_t { Open, Closed, Cancelled };

struct QueueSnapshot {
  QueueState state = QueueState::Open;
  std::size_t size = 0;
  std::size_t waiting_push = 0;
  std::size_t waiting_pop = 0;
};

class CancellableTicketQueue {
 public:
  using Clock = std::chrono::steady_clock;
  explicit CancellableTicketQueue(std::size_t capacity);
  CancellableTicketQueue(const CancellableTicketQueue&) = delete;
  CancellableTicketQueue& operator=(const CancellableTicketQueue&) = delete;
  QueueStatus status() const noexcept { return status_; }

  // Refused operations never mutate queue or caller output. A valid operation
  // already possible at admission can succeed even at/past the deadline.
  // Clock::time_point::max() (the unbounded sentinel) is rejected.
  // Deadline bounds waiting for a predicate, not OS scheduling/lock admission.
  QueueStatus try_push(QueueTicket ticket) noexcept;
  QueueStatus try_pop(QueueTicket* out) noexcept;
  QueueStatus push_until(QueueTicket ticket, Clock::time_point deadline) noexcept;
  QueueStatus pop_until(QueueTicket* out, Clock::time_point deadline) noexcept;

  // Graceful close refuses further pushes, but normal consumers drain FIFO.
  // Cancel dominates even a prior close; normal consumers stop immediately.
  // The owner can explicitly recover pending entries in FIFO order after
  // cancel; no silent loss/implicit result settlement. In-flight tickets
  // already popped belong to their caller and are not recovered here.
  QueueStatus close() noexcept;
  QueueStatus cancel() noexcept;
  QueueStatus take_cancelled(QueueTicket* out) noexcept;
  QueueStatus snapshot(QueueSnapshot* out) const noexcept;

 private:
  QueueStatus push_locked(QueueTicket ticket) noexcept;
  QueueStatus pop_locked(QueueTicket* out) noexcept;
  void remove_locked(QueueTicket* out) noexcept;
  const std::size_t capacity_;
  const QueueStatus status_;
  mutable std::mutex mu_;
  std::condition_variable change_;
  std::array<QueueTicket, kMaxTicketQueueCapacity> ring_{};
  std::size_t head_ = 0;
  QueueSnapshot data_{};
};
}  // namespace mmrl_offline
#endif
