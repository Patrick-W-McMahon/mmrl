// weighted_progress.hpp: (3) deterministic weighted progress aggregator with
// explicit unknown totals and checked counters. C++17.
// Offline arithmetic; no transport or media I/O.
//
// Contract:
//  - Up to kMaxProgressTasks tasks, each with a weight >= 1 and either a known
//    total (>= 1) or an explicitly unknown total.
//  - Progress only moves forward: an update below the last value is refused
//    with Regression; above a known total with ExceedsTotal.
//    Each fixed task set is monotone; adding a task changes the denominator
//    and can lower the aggregate. Enroll the full set before reporting.
//  - An unknown total can later become known (set_total), never below the
//    work already reported.
//  - finish() marks a task complete; it counts as 1000 permille whatever its
//    total was. A second finish is AlreadyFinished; a finished task refuses updates.
//  - snapshot() floors once, after an exact rational weighted aggregate.
//    Known unfinished work contributes min(999, 1000 * done / total); finished
//    contributes 1000, unknown unfinished contributes 0 with unknown_open.
//    task_permille() separately floors the per-task value. No floating point.
//  - Refused mutation leaves task data/weight unchanged but increments the
//    saturating refusal counter. Read errors leave outputs/counter unchanged.
//    Not thread safe.
#ifndef MMRL_OFFLINE_WEIGHTED_PROGRESS_HPP
#define MMRL_OFFLINE_WEIGHTED_PROGRESS_HPP
#include <cstddef>
#include <cstdint>

namespace mmrl_offline {

constexpr std::size_t kMaxProgressTasks = 64;
constexpr std::uint64_t kPermilleFull = 1000;

enum class ProgressStatus : std::uint8_t {
  Ok = 0,
  InvalidArgument,  // weight 0 or known total 0
  DuplicateTask,
  UnknownTask,
  CapacityExceeded,
  Regression,
  ExceedsTotal,
  TotalAlreadyKnown,
  AlreadyFinished,
  Overflow          // weight admission or bounded exact arithmetic overflow
};

const char* progress_status_name(ProgressStatus s) noexcept;

struct ProgressSnapshot {
  std::uint64_t permille = 0;       // weighted, floor; 1000 only when every task is finished
  std::uint64_t total_weight = 0;
  std::size_t tasks = 0;
  std::size_t finished = 0;
  std::size_t unknown_open = 0;     // unfinished tasks whose total is still unknown
  bool determinate = true;          // unknown_open == 0
  bool complete = false;            // tasks > 0 and finished == tasks
};

class WeightedProgress {
 public:
  ProgressStatus add_task(std::uint32_t id, std::uint64_t weight, bool total_known,
                          std::uint64_t total) noexcept;
  ProgressStatus update(std::uint32_t id, std::uint64_t done) noexcept;
  ProgressStatus set_total(std::uint32_t id, std::uint64_t total) noexcept;
  ProgressStatus finish(std::uint32_t id) noexcept;
  ProgressStatus snapshot(ProgressSnapshot* out) const noexcept;
  ProgressStatus task_permille(std::uint32_t id, std::uint64_t* out) const noexcept;

  std::size_t task_count() const noexcept { return count_; }
  std::uint64_t refused_count() const noexcept { return refused_; }

 private:
  struct Task {
    std::uint32_t id = 0;
    std::uint64_t weight = 0;
    bool total_known = false;
    std::uint64_t total = 0;
    std::uint64_t done = 0;
    bool finished = false;
  };
  Task* find(std::uint32_t id) noexcept;
  const Task* find(std::uint32_t id) const noexcept;
  static std::uint64_t permille_of(const Task& t) noexcept;
  ProgressStatus refuse(ProgressStatus s) noexcept;

  Task tasks_[kMaxProgressTasks];
  std::size_t count_ = 0;
  std::uint64_t total_weight_ = 0;
  std::uint64_t refused_ = 0;
};

}  // namespace mmrl_offline
#endif
