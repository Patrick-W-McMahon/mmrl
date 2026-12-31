// Pure numeric offline cost estimate. No resource reservation, allocation,
// scheduler, runtime authority, media or transport operations.
#ifndef MMRL_OFFLINE_RESOURCE_BUDGET_PLAN_HPP
#define MMRL_OFFLINE_RESOURCE_BUDGET_PLAN_HPP
#include <cstdint>

namespace mmrl_offline {

// Matches the offline WorkloadConfig and retiring lease limits; this planner
// does not allocate a lease and cannot predict its availability.
constexpr std::uint32_t kMaxBudgetPlanWorkers = 64;

struct ResourceBudgetRequest {
  std::uint64_t budget_bytes = 0;
  std::uint64_t fixed_bytes = 0;
  std::uint64_t item_count = 0;
  // Caller-declared persistent accounting cost per item (not item contents).
  std::uint64_t bytes_per_item = 0;
  std::uint64_t buffer_bytes_per_worker = 0; // must be positive
  std::uint64_t overhead_bytes_per_worker = 0;
  std::uint32_t requested_workers = 1; // 1..64
};

struct ResourceBudgetPlan {
  std::uint64_t fixed_and_item_bytes = 0;
  std::uint64_t bytes_per_worker = 0;
  std::uint32_t feasible_workers = 0;
  std::uint64_t estimated_bytes = 0;
  std::uint64_t remaining_bytes = 0;
};

enum class BudgetPlanStatus : std::uint8_t {
  Ok = 0,
  InvalidArgument,
  Overflow,
  FixedCostExceedsBudget
};

// On success, choose the largest count <= requested_workers and item_count
// whose declared cost fits budget_bytes. Zero feasible workers is a valid
// result (including zero items). Zero budget is valid. All input cost terms
// are checked even if no workers are feasible. No memory/lease availability
// is asserted; caller must account separately for unmodeled costs.
// All failures leave *out unchanged; out must not be null.
BudgetPlanStatus plan_resource_budget(ResourceBudgetRequest request,
                                       ResourceBudgetPlan* out) noexcept;

} // namespace mmrl_offline
#endif
