#include "mmrl_offline/resource_budget_plan.hpp"
#include "offline_test_harness.hpp"
#include <limits>

using namespace mmrl_offline;

namespace {

constexpr auto max_u64 = (std::numeric_limits<std::uint64_t>::max)();
constexpr ResourceBudgetPlan sentinel{11, 22, 33, 44, 55};

bool equal(ResourceBudgetPlan a, ResourceBudgetPlan b) {
  return a.fixed_and_item_bytes == b.fixed_and_item_bytes &&
      a.bytes_per_worker == b.bytes_per_worker &&
      a.feasible_workers == b.feasible_workers &&
      a.estimated_bytes == b.estimated_bytes &&
      a.remaining_bytes == b.remaining_bytes;
}

void refusal(ResourceBudgetRequest request, BudgetPlanStatus expected) {
  auto result = sentinel;
  CHECK(plan_resource_budget(request, &result) == expected);
  CHECK(equal(result, sentinel));
}

void invalid_request() {
  const ResourceBudgetRequest request{100, 0, 10, 0, 1, 0, 1};
  CHECK(plan_resource_budget(request, nullptr) == BudgetPlanStatus::InvalidArgument);
  auto invalid = request;
  invalid.requested_workers = 0;
  refusal(invalid, BudgetPlanStatus::InvalidArgument);
  invalid.requested_workers = 65;
  refusal(invalid, BudgetPlanStatus::InvalidArgument);
  invalid = request;
  invalid.buffer_bytes_per_worker = 0;
  refusal(invalid, BudgetPlanStatus::InvalidArgument);
}

void zero_and_fixed_cost() {
  ResourceBudgetPlan result;
  CHECK(plan_resource_budget({0, 0, 0, max_u64, 1, 0, 64}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {0, 1, 0, 0, 0}));
  CHECK(plan_resource_budget({0, 0, 1, 0, 1, 0, 1}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {0, 1, 0, 0, 0}));
  CHECK(plan_resource_budget({9, 4, 5, 1, 1, 0, 4}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {9, 1, 0, 9, 0}));
  refusal({8, 4, 5, 1, 1, 0, 4}, BudgetPlanStatus::FixedCostExceedsBudget);
}

void overflow_cases() {
  refusal({max_u64, 0, max_u64, 2, 1, 0, 1}, BudgetPlanStatus::Overflow);
  refusal({max_u64, max_u64, 1, 1, 1, 0, 1}, BudgetPlanStatus::Overflow);
  refusal({max_u64, 0, 0, 0, max_u64, 1, 1}, BudgetPlanStatus::Overflow);
}

void bounded_workers() {
  ResourceBudgetPlan result;
  CHECK(plan_resource_budget({1000, 0, 1000, 0, 1, 0, 64}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {0, 1, 64, 64, 936}));
  CHECK(plan_resource_budget({1000, 5, 2, 1, 3, 2, 64}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {7, 5, 2, 17, 983}));
  CHECK(plan_resource_budget({35, 5, 10, 1, 3, 2, 64}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {15, 5, 4, 35, 0}));
  CHECK(plan_resource_budget({34, 5, 10, 1, 3, 2, 64}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {15, 5, 3, 30, 4}));
}

void extreme_budget() {
  ResourceBudgetPlan result;
  CHECK(plan_resource_budget({max_u64, 0, 64, 0, max_u64, 0, 64}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {0, max_u64, 1, max_u64, 0}));
  CHECK(plan_resource_budget({max_u64, max_u64, 0, 0, 1, 0, 1}, &result) == BudgetPlanStatus::Ok);
  CHECK(equal(result, {max_u64, 1, 0, max_u64, 0}));
}

void brute_force_small_inputs() {
  // Independent enumeration of all feasible counts in a small safe domain.
  for (std::uint64_t budget = 0; budget <= 16; ++budget) {
    for (std::uint64_t fixed = 0; fixed <= 4; ++fixed) {
      for (std::uint64_t items = 0; items <= 6; ++items) {
        for (std::uint64_t item_bytes = 0; item_bytes <= 3; ++item_bytes) {
          for (std::uint64_t buffer = 1; buffer <= 3; ++buffer) {
            for (std::uint64_t overhead = 0; overhead <= 2; ++overhead) {
              for (std::uint32_t requested = 1; requested <= 5; ++requested) {
                const ResourceBudgetRequest input{budget, fixed, items, item_bytes, buffer, overhead, requested};
                const auto base = fixed + items * item_bytes;
                const auto each = buffer + overhead;
                if (base > budget) {
                  refusal(input, BudgetPlanStatus::FixedCostExceedsBudget);
                  continue;
                }
                std::uint32_t expected = 0;
                for (std::uint32_t n = 1; n <= requested && n <= items; ++n) {
                  if (base + n * each <= budget) expected = n;
                }
                const auto used = base + expected * each;
                ResourceBudgetPlan result = sentinel;
                CHECK(plan_resource_budget(input, &result) == BudgetPlanStatus::Ok);
                CHECK(equal(result, {base, each, expected, used, budget - used}));
              }
            }
          }
        }
      }
    }
  }
}

} // namespace

int main() {
  const offline_test::TestCase cases[] = {
      OFFLINE_TEST(invalid_request), OFFLINE_TEST(zero_and_fixed_cost),
      OFFLINE_TEST(overflow_cases), OFFLINE_TEST(bounded_workers),
      OFFLINE_TEST(extreme_budget), OFFLINE_TEST(brute_force_small_inputs)};
  return offline_test::run_all(cases, sizeof cases / sizeof cases[0], "resource_budget_plan");
}
