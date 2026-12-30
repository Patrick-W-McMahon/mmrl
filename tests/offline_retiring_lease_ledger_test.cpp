// Actual bounded synthetic lease contracts; adapted from R7 planned cases.
#include <cstddef>
#include <cstdint>
#include <utility>
#include <limits>
#include <type_traits>
#include <thread>
#include <array>

#include "mmrl_offline/retiring_lease_ledger.hpp"
#include "offline_test_harness.hpp"

using namespace mmrl_offline;


namespace {

RetiringLedgerConfig cfg(std::size_t slots, std::uint64_t budget, std::uint32_t retire_at) {
  RetiringLedgerConfig c;
  c.slots = slots;
  c.unit_budget = budget;
  c.retire_at_generation = retire_at;
  return c;
}

bool all_identities_hold(const RetiringLeaseLedger& l) {
  const RetiringLeaseCounters c = l.counters();
  return c.acquired == c.released + c.outstanding &&
    c.provisional_reserved == c.provisional_committed + c.provisional_rolled_back + c.provisional_outstanding &&
    (c.provisional_outstanding != 0 || c.provisional_units == 0) &&
    (c.outstanding != 0 || c.units_in_use == 0) &&
    c.refused_acquires == c.refused_invalid + c.refused_slots_busy + c.refused_generations_exhausted + c.refused_budget;
}

void rollback_consumes_no_generation() {
  // retire_at 2: under R6 (release on refusal) two refused admissions would
  // have retired the only slot. Ten rollbacks leave it at generation 1.
  RetiringLeaseLedger l(cfg(1, 1, 2));
  for (int i = 0; i < 10; ++i) {
    RetiringLease p;
    CHECK(l.reserve(7, 1, &p) == RetiringLeaseStatus::Ok);
    CHECK(p.provisional());
    CHECK(p.rollback() == RetiringLeaseStatus::Ok);
    CHECK(!p.held());
    CHECK(all_identities_hold(l));
  }
  CHECK(!l.slot_retired(0));
  RetiringLease a;
  CHECK(l.acquire(1, 1, &a) == RetiringLeaseStatus::Ok);
  CHECK(a.generation() == 1);
  const RetiringLeaseCounters c = l.counters();
  CHECK(c.provisional_reserved == 10 && c.provisional_rolled_back == 10 && c.provisional_committed == 0);
  CHECK(c.acquired == 1 && c.released == 0 && c.retired_slots == 0);
}

void provisional_lease_is_invisible_to_ids() {
  RetiringLeaseLedger l(cfg(1, 4, kDefaultRetireAtGeneration));
  RetiringLease p;
  CHECK(l.reserve(3, 2, &p) == RetiringLeaseStatus::Ok);
  CHECK(p.held() && p.provisional() && p.generation() == 0 && p.slot() == 0);
  CHECK(!l.slot_matches(0, 1));
  CHECK(!l.slot_matches(0, 0));
  CHECK(l.release_by_id(0, 1) == RetiringLeaseStatus::StaleLease);  // nothing released
  RetiringLeaseCounters c = l.counters();
  CHECK(c.outstanding == 0 && c.units_in_use == 0 && c.acquired == 0);
  CHECK(c.provisional_outstanding == 1 && c.provisional_units == 2);
  CHECK(all_identities_hold(l));
  CHECK(p.commit() == RetiringLeaseStatus::Ok);
  CHECK(!p.provisional() && p.generation() == 1 && l.slot_matches(0, 1));
  c = l.counters();
  CHECK(c.outstanding == 1 && c.units_in_use == 2 && c.acquired == 1);
  CHECK(c.provisional_outstanding == 0 && c.provisional_units == 0 && c.provisional_committed == 1);
  CHECK(all_identities_hold(l));
}

void provisional_holds_slot_and_budget() {
  RetiringLeaseLedger l(cfg(2, 3, kDefaultRetireAtGeneration));
  RetiringLease p;
  CHECK(l.reserve(1, 2, &p) == RetiringLeaseStatus::Ok);
  RetiringLease a;
  CHECK(l.acquire(2, 2, &a) == RetiringLeaseStatus::BudgetExceeded);  // 2 provisional + 2 > 3
  CHECK(!a.held());
  CHECK(l.acquire(2, 1, &a) == RetiringLeaseStatus::Ok);
  CHECK(a.slot() == 1);  // slot 0 is held by the provisional lease
  RetiringLease b;
  CHECK(l.reserve(3, 1, &b) == RetiringLeaseStatus::SlotsBusy);
  const RetiringLeaseCounters c = l.counters();
  CHECK(c.refused_budget == 1 && c.refused_slots_busy == 1 && c.refused_acquires == 2);
  CHECK(all_identities_hold(l));
}

void handle_calls_on_wrong_phase_are_refused() {
  RetiringLeaseLedger l(cfg(1, 1, kDefaultRetireAtGeneration));
  RetiringLease empty;
  CHECK(empty.commit() == RetiringLeaseStatus::NotHeld);
  CHECK(empty.rollback() == RetiringLeaseStatus::NotHeld);
  RetiringLease p;
  CHECK(l.reserve(1, 1, &p) == RetiringLeaseStatus::Ok);
  CHECK(p.release() == RetiringLeaseStatus::InvalidArgument);  // commit or roll back instead
  CHECK(p.provisional());
  CHECK(p.commit() == RetiringLeaseStatus::Ok);
  CHECK(p.commit() == RetiringLeaseStatus::InvalidArgument);
  CHECK(p.rollback() == RetiringLeaseStatus::InvalidArgument);
  CHECK(p.release() == RetiringLeaseStatus::Ok);
  CHECK(p.release() == RetiringLeaseStatus::AlreadyReleased);
  CHECK(p.commit() == RetiringLeaseStatus::NotHeld);
  CHECK(all_identities_hold(l));
}

void destructor_rolls_back_a_provisional_lease() {
  RetiringLeaseLedger l(cfg(1, 1, 1));  // retire_at 1: one committed release retires the slot
  {
    RetiringLease p;
    CHECK(l.reserve(1, 1, &p) == RetiringLeaseStatus::Ok);
  }
  RetiringLeaseCounters c = l.counters();
  CHECK(c.provisional_rolled_back == 1 && c.provisional_outstanding == 0);
  CHECK(c.released == 0 && c.released_by_destructor == 0 && c.retired_slots == 0);
  RetiringLease a;
  CHECK(l.acquire(1, 1, &a) == RetiringLeaseStatus::Ok);
  CHECK(a.generation() == 1);
  CHECK(a.release() == RetiringLeaseStatus::Ok);
  CHECK(l.slot_retired(0));
  RetiringLease b;
  CHECK(l.reserve(1, 1, &b) == RetiringLeaseStatus::GenerationsExhausted);
  CHECK(all_identities_hold(l));
}

void move_assignment_is_forbidden() {
  CHECK(!std::is_move_assignable<RetiringLease>::value);
  CHECK(!std::is_copy_constructible<RetiringLease>::value);
  CHECK(std::is_nothrow_move_constructible<RetiringLease>::value);
}
void move_construction_carries_the_provisional_phase() {
  RetiringLeaseLedger l(cfg(1, 1, kDefaultRetireAtGeneration));
  RetiringLease p;
  CHECK(l.reserve(1, 1, &p) == RetiringLeaseStatus::Ok);
  RetiringLease q(std::move(p));
  CHECK(!p.held());
  CHECK(q.provisional() && q.generation() == 0);
  CHECK(q.commit() == RetiringLeaseStatus::Ok);
  CHECK(q.generation() == 1);
  CHECK(all_identities_hold(l));
}

void committed_lease_retires_exactly_as_in_r5() {
  RetiringLeaseLedger l(cfg(1, 1, 2));
  for (std::uint32_t expected_gen = 1; expected_gen <= 2; ++expected_gen) {
    RetiringLease p;
    CHECK(l.reserve(1, 1, &p) == RetiringLeaseStatus::Ok);
    CHECK(p.commit() == RetiringLeaseStatus::Ok);
    CHECK(p.generation() == expected_gen);
    CHECK(p.release() == RetiringLeaseStatus::Ok);
  }
  CHECK(l.slot_retired(0));
  CHECK(l.release_by_id(0, 1) == RetiringLeaseStatus::StaleLease);
  CHECK(l.release_by_id(0, 2) == RetiringLeaseStatus::StaleLease);
  RetiringLease r;
  CHECK(l.reserve(1, 1, &r) == RetiringLeaseStatus::GenerationsExhausted);
  CHECK(all_identities_hold(l));
}

void invalid_config_queries_fail_closed() {
  RetiringLeaseLedger l(cfg(65, 1, 1));
  CHECK(l.status()==RetiringLeaseStatus::InvalidConfig);
  CHECK(!l.slot_retired(64) && !l.slot_matches(64,1));
  CHECK(!l.slot_retired(0) && !l.slot_matches(0,1));
  RetiringLease a;
  CHECK(l.acquire(0,1,&a)==RetiringLeaseStatus::InvalidConfig);
  CHECK(l.reserve(0,1,&a)==RetiringLeaseStatus::InvalidConfig);
  CHECK(l.release_by_id(64,1)==RetiringLeaseStatus::InvalidConfig);
  CHECK(!a.held() && l.counters().live_slots==0);
  RetiringLeaseLedger b(cfg(0,1,1));
  CHECK(b.status()==RetiringLeaseStatus::InvalidConfig && !b.slot_retired(0));
}
void maximum_budget_and_refusal_are_transactional() {
  const auto max=(std::numeric_limits<std::uint64_t>::max)();
  RetiringLeaseLedger l(cfg(2,max,2));
  RetiringLease p, a;
  CHECK(l.reserve(7,max,&p)==RetiringLeaseStatus::Ok);
  CHECK(l.acquire(9,1,&a)==RetiringLeaseStatus::BudgetExceeded && !a.held());
  CHECK(l.reserve(9,1,&p)==RetiringLeaseStatus::InvalidArgument && p.units()==max && p.owner_tag()==7);
  CHECK(l.reserve(0,0,&a)==RetiringLeaseStatus::InvalidArgument);
  CHECK(l.reserve(0,1,nullptr)==RetiringLeaseStatus::InvalidArgument);
  CHECK(p.commit()==RetiringLeaseStatus::Ok && l.counters().units_in_use==max);
  CHECK(p.release()==RetiringLeaseStatus::Ok && l.counters().units_in_use==0);
  CHECK(all_identities_hold(l));
}
void stale_id_cannot_release_new_generation() {
  RetiringLeaseLedger l(cfg(1,1,3));
  RetiringLease a,b;
  CHECK(l.acquire(1,1,&a)==RetiringLeaseStatus::Ok);
  auto old=a.generation();
  CHECK(l.release_by_id(0,old)==RetiringLeaseStatus::Ok);
  CHECK(l.reserve(2,1,&b)==RetiringLeaseStatus::Ok);
  CHECK(l.release_by_id(0,old)==RetiringLeaseStatus::StaleLease && b.provisional());
  CHECK(b.commit()==RetiringLeaseStatus::Ok && b.generation()==old+1);
  CHECK(a.release()==RetiringLeaseStatus::StaleLease && !a.held());
  CHECK(l.slot_matches(0,b.generation()) && b.release()==RetiringLeaseStatus::Ok);
  CHECK(all_identities_hold(l));
}
void independent_handles_bounded_threads() {
  RetiringLeaseLedger l(cfg(8,8,3));
  std::array<bool,8> success{};
  std::array<std::thread,8> workers;
  bool created_all=true;
  try {
    for(std::size_t i=0;i<workers.size();++i) workers[i]=std::thread([&,i]{
    RetiringLease p;
    success[i]=l.reserve(i,1,&p)==RetiringLeaseStatus::Ok &&
      p.commit()==RetiringLeaseStatus::Ok && p.release()==RetiringLeaseStatus::Ok;
    });
  } catch (...) { created_all=false; }
  for(auto& t:workers)if(t.joinable())t.join();
  CHECK(created_all);
  if(!created_all)return;
  for(bool ok:success) CHECK(ok);
  CHECK(l.counters().acquired==8 && l.counters().released==8 && l.counters().outstanding==0);
  CHECK(all_identities_hold(l));
}
void provisional_output_reuse_after_explicit_release() {
  RetiringLeaseLedger l(cfg(1,2,3));
  RetiringLease a;
  CHECK(l.acquire(1,1,&a)==RetiringLeaseStatus::Ok);
  CHECK(a.release()==RetiringLeaseStatus::Ok);
  CHECK(l.reserve(2,2,&a)==RetiringLeaseStatus::Ok && a.owner_tag()==2 && a.provisional());
  CHECK(a.rollback()==RetiringLeaseStatus::Ok && !a.held() && !a.provisional());
  CHECK(a.release()==RetiringLeaseStatus::NotHeld);
  CHECK(l.acquire(3,1,&a)==RetiringLeaseStatus::Ok && a.generation()==2);
}
}  // namespace

int main() {
  const offline_test::TestCase cases[] = {
      OFFLINE_TEST(rollback_consumes_no_generation),
      OFFLINE_TEST(provisional_lease_is_invisible_to_ids),
      OFFLINE_TEST(provisional_holds_slot_and_budget),
      OFFLINE_TEST(handle_calls_on_wrong_phase_are_refused),
      OFFLINE_TEST(destructor_rolls_back_a_provisional_lease),
      OFFLINE_TEST(move_assignment_is_forbidden),
      OFFLINE_TEST(move_construction_carries_the_provisional_phase),
      OFFLINE_TEST(committed_lease_retires_exactly_as_in_r5),
      OFFLINE_TEST(invalid_config_queries_fail_closed),
      OFFLINE_TEST(maximum_budget_and_refusal_are_transactional),
      OFFLINE_TEST(stale_id_cannot_release_new_generation),
      OFFLINE_TEST(independent_handles_bounded_threads),
      OFFLINE_TEST(provisional_output_reuse_after_explicit_release),
  };
  return offline_test::run_all(cases, sizeof cases / sizeof cases[0], "retiring_lease_ledger");
}
