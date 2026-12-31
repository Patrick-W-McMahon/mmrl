#include "resource_budget_plan.hpp"
#include "checked_math.hpp"
#include <algorithm>

namespace mmrl_offline {

BudgetPlanStatus plan_resource_budget(ResourceBudgetRequest request,
                                       ResourceBudgetPlan* out) noexcept {
  if (out == nullptr || request.requested_workers == 0 ||
      request.requested_workers > kMaxBudgetPlanWorkers ||
      request.buffer_bytes_per_worker == 0) {
    return BudgetPlanStatus::InvalidArgument;
  }

  ResourceBudgetPlan result;
  std::uint64_t item_cost = 0;
  if (!checked_mul(request.item_count, request.bytes_per_item, &item_cost) ||
      !checked_add(request.fixed_bytes, item_cost, &result.fixed_and_item_bytes) ||
      !checked_add(request.buffer_bytes_per_worker, request.overhead_bytes_per_worker,
                   &result.bytes_per_worker)) {
    return BudgetPlanStatus::Overflow;
  }
  std::uint64_t available = 0;
  if (!checked_sub(request.budget_bytes, result.fixed_and_item_bytes, &available)) {
    return BudgetPlanStatus::FixedCostExceedsBudget;
  }
  const auto count = std::min({std::uint64_t{request.requested_workers},
                               request.item_count, available / result.bytes_per_worker});
  // The division above bounds the product; still check both operations.
  std::uint64_t worker_cost = 0;
  if (!checked_mul(count, result.bytes_per_worker, &worker_cost) ||
      !checked_add(result.fixed_and_item_bytes, worker_cost, &result.estimated_bytes) ||
      !checked_sub(request.budget_bytes, result.estimated_bytes, &result.remaining_bytes)) {
    return BudgetPlanStatus::Overflow;
  }
  result.feasible_workers = static_cast<std::uint32_t>(count);
  *out = result;
  return BudgetPlanStatus::Ok;
}

} // namespace mmrl_offline
