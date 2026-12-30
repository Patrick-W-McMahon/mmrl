// test_terminal_ack_ledger.cpp: R5 task (7). Duplicate, conflicting, stale
// (after cleanup), unknown and early-cleanup terminal acknowledgements.
// C++17. Synthetic numeric records only.
#include <atomic>
#include <thread>

#include "mmrl_offline/terminal_ack_ledger.hpp"
#include "offline_test_harness.hpp"

using mmrl_offline::kMaxTerminalAckJobs;
using mmrl_offline::ResultKind;
using mmrl_offline::TerminalAckLedger;
using mmrl_offline::TerminalAckOutcome;
using mmrl_offline::TerminalAckRecord;
using mmrl_offline::TerminalAckCounters;
using mmrl_offline::result_kind_in_range;

namespace {

void first_terminal_is_accepted_and_recorded() {
  TerminalAckLedger l;
  CHECK(l.expect(5) == TerminalAckOutcome::Accepted);
  CHECK(!l.all_acknowledged());
  CHECK(l.acknowledge(5, ResultKind::Completed, 99, 0) == TerminalAckOutcome::Accepted);
  TerminalAckRecord r;
  CHECK(l.record(5, &r));
  CHECK(r.acknowledged && !r.cleaned_up && r.kind == ResultKind::Completed && r.value == 99);
  CHECK(l.all_acknowledged());
}

void identical_repeat_is_duplicate_and_ignored() {
  TerminalAckLedger l;
  CHECK(l.expect(1) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(1, ResultKind::Failed, 0, -7) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(1, ResultKind::Failed, 0, -7) == TerminalAckOutcome::Duplicate);
  CHECK(l.counters().duplicates == 1 && l.counters().accepted == 1);
}

void different_repeat_is_conflicting_and_first_wins() {
  TerminalAckLedger l;
  CHECK(l.expect(1) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(1, ResultKind::Completed, 10, 0) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(1, ResultKind::Completed, 11, 0) == TerminalAckOutcome::Conflicting);
  CHECK(l.acknowledge(1, ResultKind::Cancelled, 0, 0) == TerminalAckOutcome::Conflicting);
  TerminalAckRecord r;
  CHECK(l.record(1, &r) && r.kind == ResultKind::Completed && r.value == 10);
  CHECK(l.counters().conflicting == 2);
}

void terminal_after_cleanup_is_stale() {
  TerminalAckLedger l;
  CHECK(l.expect(3) == TerminalAckOutcome::Accepted);
  CHECK(l.cleanup(3) == TerminalAckOutcome::NotAcknowledged);  // early cleanup refused
  CHECK(l.acknowledge(3, ResultKind::Cancelled, 0, 0) == TerminalAckOutcome::Accepted);
  CHECK(l.cleanup(3) == TerminalAckOutcome::Accepted);
  CHECK(l.cleanup(3) == TerminalAckOutcome::AfterCleanup);
  CHECK(l.acknowledge(3, ResultKind::Cancelled, 0, 0) == TerminalAckOutcome::AfterCleanup);
  const auto c = l.counters();
  CHECK(c.early_cleanups == 1 && c.cleanups == 1 && c.after_cleanup == 2);
}

void unknown_and_pending_are_refused() {
  TerminalAckLedger l;
  CHECK(l.acknowledge(42, ResultKind::Completed, 1, 0) == TerminalAckOutcome::UnknownJob);
  CHECK(l.cleanup(42) == TerminalAckOutcome::UnknownJob);
  CHECK(l.expect(42) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(42, ResultKind::Pending, 0, 0) == TerminalAckOutcome::NotTerminal);
  CHECK(l.expect(0) == TerminalAckOutcome::InvalidArgument);
  CHECK(l.expect(42) == TerminalAckOutcome::Duplicate);
  const auto c = l.counters();
  CHECK(c.unknown_job == 2 && c.not_terminal == 1);
}

void capacity_is_explicit() {
  TerminalAckLedger l;
  for (std::uint32_t id = 1; id <= kMaxTerminalAckJobs; ++id) CHECK(l.expect(id) == TerminalAckOutcome::Accepted);
  CHECK(l.expect(static_cast<std::uint32_t>(kMaxTerminalAckJobs) + 1) == TerminalAckOutcome::Full);
  CHECK(l.registered() == kMaxTerminalAckJobs);
}

void racing_duplicates_accept_exactly_once() {
  TerminalAckLedger l;
  CHECK(l.expect(9) == TerminalAckOutcome::Accepted);
  std::atomic<int> accepted{0}, duplicates{0};
  std::thread threads[8];
  for (auto& t : threads) {
    t = std::thread([&] {
      const TerminalAckOutcome o = l.acknowledge(9, ResultKind::Completed, 5, 0);
      if (o == TerminalAckOutcome::Accepted) accepted.fetch_add(1);
      if (o == TerminalAckOutcome::Duplicate) duplicates.fetch_add(1);
    });
  }
  for (auto& t : threads) t.join();
  CHECK(accepted.load() == 1 && duplicates.load() == 7);
}

void pending_after_cleanup_is_reported_as_stale() {
  TerminalAckLedger l;
  CHECK(l.expect(4) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(4, ResultKind::Completed, 1, 0) == TerminalAckOutcome::Accepted);
  CHECK(l.cleanup(4) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(4, ResultKind::Pending, 0, 0) == TerminalAckOutcome::AfterCleanup);  // R5: NotTerminal
  const TerminalAckCounters c = l.counters();
  CHECK(c.after_cleanup == 1 && c.not_terminal == 0);
}

void out_of_range_kind_is_refused_and_changes_nothing() {
  TerminalAckLedger l;
  CHECK(l.expect(2) == TerminalAckOutcome::Accepted);
  const ResultKind bogus = static_cast<ResultKind>(9);
  CHECK(!result_kind_in_range(bogus));
  CHECK(l.acknowledge(2, bogus, 0, 0) == TerminalAckOutcome::InvalidArgument);
  TerminalAckRecord r;
  CHECK(l.record(2, &r) && !r.acknowledged && r.kind == ResultKind::Pending);
  // The refused call did not use up the first terminal.
  CHECK(l.acknowledge(2, ResultKind::Failed, 0, -3) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(2, bogus, 0, -3) == TerminalAckOutcome::InvalidArgument);  // not Conflicting
  const TerminalAckCounters c = l.counters();
  CHECK(c.invalid_kind == 2 && c.accepted == 1 && c.conflicting == 0);
}

void out_of_range_kind_after_cleanup_is_stale() {
  TerminalAckLedger l;
  CHECK(l.expect(6) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(6, ResultKind::Cancelled, 0, 0) == TerminalAckOutcome::Accepted);
  CHECK(l.cleanup(6) == TerminalAckOutcome::Accepted);
  CHECK(l.acknowledge(6, static_cast<ResultKind>(200), 0, 0) == TerminalAckOutcome::AfterCleanup);
  CHECK(l.counters().invalid_kind == 0);
}

void every_valid_kind_is_in_range() {
  CHECK(result_kind_in_range(ResultKind::Pending));
  CHECK(result_kind_in_range(ResultKind::Completed));
  CHECK(result_kind_in_range(ResultKind::Failed));
  CHECK(result_kind_in_range(ResultKind::Cancelled));
  CHECK(!result_kind_in_range(static_cast<ResultKind>(4)));
}

void lifetime_capacity_is_not_freed_by_cleanup() {
  TerminalAckLedger l;
  for (std::uint32_t id = 1; id <= kMaxTerminalAckJobs; ++id) {
    CHECK(l.expect(id) == TerminalAckOutcome::Accepted);
    CHECK(l.acknowledge(id, ResultKind::Completed, id, 0) == TerminalAckOutcome::Accepted);
    CHECK(l.cleanup(id) == TerminalAckOutcome::Accepted);
  }
  CHECK(l.expect(static_cast<std::uint32_t>(kMaxTerminalAckJobs) + 1) == TerminalAckOutcome::Full);
  CHECK(l.expect(1) == TerminalAckOutcome::Duplicate);  // a cleaned-up id is never registered again
  CHECK(l.registered() == kMaxTerminalAckJobs && l.all_acknowledged());
}

void unknown_job_wins_over_every_other_check() {
  TerminalAckLedger l;
  CHECK(l.acknowledge(77, static_cast<ResultKind>(9), 0, 0) == TerminalAckOutcome::UnknownJob);
  CHECK(l.acknowledge(77, ResultKind::Pending, 0, 0) == TerminalAckOutcome::UnknownJob);
  const TerminalAckCounters c = l.counters();
  CHECK(c.unknown_job == 2 && c.invalid_kind == 0 && c.not_terminal == 0);
}


void counters_distinguish_registration_refusals_and_queries_do_not_count() {
  TerminalAckLedger l;
  CHECK(l.all_acknowledged() && l.registered()==0);
  CHECK(l.expect(0)==TerminalAckOutcome::InvalidArgument);
  for(std::uint32_t id=1;id<=kMaxTerminalAckJobs;++id) CHECK(l.expect(id)==TerminalAckOutcome::Accepted);
  CHECK(l.expect(1)==TerminalAckOutcome::Duplicate);
  CHECK(l.expect(kMaxTerminalAckJobs+1)==TerminalAckOutcome::Full);
  TerminalAckRecord r; r.job_id=99;
  CHECK(!l.record(999,&r) && r.job_id==99);
  CHECK(!l.record(1,nullptr));
  const auto counters=l.counters();
  CHECK(counters.expected==kMaxTerminalAckJobs && counters.duplicate_expect==1 &&
        counters.full_expect==1 && counters.invalid_expect==1);
  CHECK(counters.unknown_job==0 && counters.duplicates==0 && counters.accepted==0);
}

void retains_exact_numeric_tuple_and_local_scope() {
  TerminalAckLedger a,b;
  CHECK(a.expect(1)==TerminalAckOutcome::Accepted);
  CHECK(b.expect(1)==TerminalAckOutcome::Accepted);
  CHECK(a.acknowledge(1,ResultKind::Completed,7,-5)==TerminalAckOutcome::Accepted);
  CHECK(a.acknowledge(1,ResultKind::Completed,7,0)==TerminalAckOutcome::Conflicting);
  CHECK(a.acknowledge(1,ResultKind::Completed,7,-5)==TerminalAckOutcome::Duplicate);
  CHECK(a.cleanup(1)==TerminalAckOutcome::Accepted);
  TerminalAckRecord r;
  CHECK(a.record(1,&r) && r.cleaned_up && r.job_id==1 && r.kind==ResultKind::Completed && r.value==7 && r.error_code==-5);
  CHECK(b.record(1,&r) && !r.acknowledged && !r.cleaned_up && r.kind==ResultKind::Pending);
  CHECK(b.acknowledge(1,ResultKind::Failed,0,-7)==TerminalAckOutcome::Accepted);
  CHECK(a.acknowledge(1,ResultKind::Failed,0,-7)==TerminalAckOutcome::AfterCleanup);
  CHECK(a.record(1,&r) && r.value==7 && r.error_code==-5);
}

}  // namespace

int main() {
  const offline_test::TestCase cases[] = {
      OFFLINE_TEST(first_terminal_is_accepted_and_recorded),
      OFFLINE_TEST(identical_repeat_is_duplicate_and_ignored),
      OFFLINE_TEST(different_repeat_is_conflicting_and_first_wins),
      OFFLINE_TEST(terminal_after_cleanup_is_stale),
      OFFLINE_TEST(unknown_and_pending_are_refused),
      OFFLINE_TEST(capacity_is_explicit),
      OFFLINE_TEST(racing_duplicates_accept_exactly_once),
      OFFLINE_TEST(pending_after_cleanup_is_reported_as_stale),
      OFFLINE_TEST(out_of_range_kind_is_refused_and_changes_nothing),
      OFFLINE_TEST(out_of_range_kind_after_cleanup_is_stale),
      OFFLINE_TEST(every_valid_kind_is_in_range),
      OFFLINE_TEST(lifetime_capacity_is_not_freed_by_cleanup),
      OFFLINE_TEST(unknown_job_wins_over_every_other_check),
      OFFLINE_TEST(counters_distinguish_registration_refusals_and_queries_do_not_count),
      OFFLINE_TEST(retains_exact_numeric_tuple_and_local_scope),
  };
  return offline_test::run_all(cases, sizeof cases / sizeof cases[0], "terminal_ack_ledger");
}
