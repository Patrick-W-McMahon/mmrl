// test_result_collector.cpp: regression fixtures for (6) ResultCollector.
// Synthetic results only; threads are local to each case.
#include <cstdint>
#include <thread>
#include <vector>

#include "mmrl_offline/result_collector.hpp"
#include "offline_test_harness.hpp"

using namespace mmrl_offline;

namespace {

void invalid_capacity_refuses() {
  ResultCollector a(0);
  ResultCollector b(kMaxCollectorCapacity + 1);
  std::uint64_t t = 0;
  CHECK(a.reserve(1, &t) == CollectorStatus::InvalidConfig);
  CHECK(b.status() == CollectorStatus::InvalidConfig);
}

void out_of_order_resolution_drains_in_submission_order() {
  ResultCollector rc(8);
  std::uint64_t t[3] = {};
  for (int i = 0; i < 3; ++i) CHECK(rc.reserve(100 + i, &t[i]) == CollectorStatus::Ok);
  CHECK(t[0] < t[1] && t[1] < t[2]);
  CHECK(rc.complete(t[2], 30) == CollectorStatus::Ok);
  CHECK(rc.complete(t[1], 20) == CollectorStatus::Ok);
  CollectedResult out[4];
  std::size_t n = 99;
  CHECK(rc.drain_ready(out, 4, &n) == CollectorStatus::Ok && n == 0);  // t[0] holds the rest back
  CHECK(rc.fail(t[0], -7) == CollectorStatus::Ok);
  CHECK(rc.drain_ready(out, 4, &n) == CollectorStatus::Ok && n == 3);
  CHECK(out[0].kind == ResultKind::Failed && out[0].error_code == -7 && out[0].submitter_tag == 100);
  CHECK(out[1].value == 20 && out[2].value == 30);
  CHECK(rc.counters().pending == 0);
}

void repeat_resolution_is_refused_and_counted() {
  ResultCollector rc(4);
  std::uint64_t t = 0;
  CHECK(rc.reserve(1, &t) == CollectorStatus::Ok);
  CHECK(rc.complete(t, 5) == CollectorStatus::Ok);
  CHECK(rc.complete(t, 6) == CollectorStatus::AlreadyResolved);
  CHECK(rc.fail(t, 1) == CollectorStatus::AlreadyResolved);
  CHECK(rc.cancel(t) == CollectorStatus::AlreadyResolved);
  CollectedResult out[1];
  std::size_t n = 0;
  CHECK(rc.drain_ready(out, 1, &n) == CollectorStatus::Ok && n == 1 && out[0].value == 5);
  CHECK(rc.counters().repeat_resolutions == 3);
}

void drained_and_unissued_tickets_are_distinct() {
  ResultCollector rc(4);
  std::uint64_t t = 0;
  CHECK(rc.complete(1, 0) == CollectorStatus::UnknownTicket);  // never issued
  CHECK(rc.reserve(1, &t) == CollectorStatus::Ok);
  CHECK(rc.cancel(t) == CollectorStatus::Ok);
  CollectedResult out[1];
  std::size_t n = 0;
  CHECK(rc.drain_ready(out, 1, &n) == CollectorStatus::Ok && n == 1);
  CHECK(rc.complete(t, 1) == CollectorStatus::StaleTicket);  // already drained
  CHECK(rc.complete(0, 1) == CollectorStatus::UnknownTicket);
  CHECK(rc.counters().unknown_tickets == 2);
  CHECK(rc.counters().stale_tickets == 1);
}

void saturation_until_drained() {
  ResultCollector rc(2);
  std::uint64_t a = 0, b = 0, c = 0;
  CHECK(rc.reserve(1, &a) == CollectorStatus::Ok);
  CHECK(rc.reserve(1, &b) == CollectorStatus::Ok);
  CHECK(rc.reserve(1, &c) == CollectorStatus::Saturated);
  CHECK(rc.complete(b, 2) == CollectorStatus::Ok);
  CHECK(rc.reserve(1, &c) == CollectorStatus::Saturated);  // resolved but not drained still counts
  CHECK(rc.complete(a, 1) == CollectorStatus::Ok);
  CollectedResult out[1];
  std::size_t n = 0;
  CHECK(rc.drain_ready(out, 1, &n) == CollectorStatus::Ok && n == 1 && out[0].sequence == a);
  CHECK(rc.reserve(1, &c) == CollectorStatus::Ok);
  CHECK(c == b + 1);
}

void close_and_cancel_all_resolve_pending() {
  ResultCollector rc(4);
  std::uint64_t t[3] = {};
  for (int i = 0; i < 3; ++i) CHECK(rc.reserve(i, &t[i]) == CollectorStatus::Ok);
  CHECK(rc.complete(t[1], 9) == CollectorStatus::Ok);
  rc.close();
  std::uint64_t extra = 0;
  CHECK(rc.reserve(9, &extra) == CollectorStatus::Closed);
  CHECK(rc.cancel_all() == 2);
  CHECK(rc.cancel_all() == 0);  // idempotent
  CollectedResult out[4];
  std::size_t n = 0;
  CHECK(rc.drain_ready(out, 4, &n) == CollectorStatus::Ok && n == 3);
  CHECK(out[0].kind == ResultKind::Cancelled && out[1].kind == ResultKind::Completed &&
        out[2].kind == ResultKind::Cancelled);
}

void partial_drain_respects_cap() {
  ResultCollector rc(4);
  std::uint64_t t = 0;
  for (int i = 0; i < 3; ++i) {
    CHECK(rc.reserve(i, &t) == CollectorStatus::Ok);
    CHECK(rc.complete(t, static_cast<std::uint64_t>(i)) == CollectorStatus::Ok);
  }
  CollectedResult out[2];
  std::size_t n = 0;
  CHECK(rc.drain_ready(out, 2, &n) == CollectorStatus::Ok && n == 2);
  CHECK(rc.drain_ready(out, 2, &n) == CollectorStatus::Ok && n == 1 && out[0].value == 2);
  CHECK(rc.drain_ready(nullptr, 1, &n) == CollectorStatus::InvalidArgument);
}

void concurrent_resolution_keeps_submission_order() {
  constexpr int kTickets = 64;
  ResultCollector rc(kTickets);
  std::vector<std::uint64_t> tickets(kTickets);
  for (int i = 0; i < kTickets; ++i) CHECK(rc.reserve(i, &tickets[i]) == CollectorStatus::Ok);
  std::vector<std::thread> workers;
  for (int w = 0; w < 4; ++w) {
    workers.emplace_back([&, w] {
      for (int i = kTickets - 1 - w; i >= 0; i -= 4) rc.complete(tickets[i], static_cast<std::uint64_t>(i));
    });
  }
  for (auto& t : workers) t.join();
  CollectedResult out[kTickets];
  std::size_t n = 0;
  CHECK(rc.drain_ready(out, kTickets, &n) == CollectorStatus::Ok && n == kTickets);
  bool ordered = true;
  for (int i = 0; i < kTickets; ++i) ordered = ordered && out[i].value == static_cast<std::uint64_t>(i);
  CHECK(ordered);
  CHECK(rc.counters().repeat_resolutions == 0);
}


void retired_slot_reuse_cannot_resolve_a_new_ticket() {
  ResultCollector rc(1);
  std::uint64_t a=0, b=0;
  CollectedResult out[1];
  std::size_t n=99;
  CHECK(rc.reserve(10, &a)==CollectorStatus::Ok);
  CHECK(rc.complete(a, 123)==CollectorStatus::Ok);
  CHECK(rc.drain_ready(out, 1, &n)==CollectorStatus::Ok && n==1 && out[0].value==123);
  CHECK(rc.reserve(20, &b)==CollectorStatus::Ok && b>a);
  CHECK(rc.complete(a, 456)==CollectorStatus::StaleTicket);
  CHECK(rc.fail(a, -5)==CollectorStatus::StaleTicket);
  CHECK(rc.cancel(a)==CollectorStatus::StaleTicket);
  CHECK(rc.drain_ready(out, 1, &n)==CollectorStatus::Ok && n==0);
  CHECK(rc.fail(b, -7)==CollectorStatus::Ok);
  CHECK(rc.drain_ready(out, 1, &n)==CollectorStatus::Ok && n==1);
  CHECK(out[0].sequence==b && out[0].submitter_tag==20 &&
        out[0].kind==ResultKind::Failed && out[0].value==0 && out[0].error_code==-7);
  CHECK(rc.counters().stale_tickets==3 && rc.counters().unknown_tickets==0);
}

void invalid_outputs_and_zero_capacity_drain_are_transactional() {
  ResultCollector rc(1);std::uint64_t t=77;
  CHECK(rc.reserve(1, nullptr)==CollectorStatus::InvalidArgument);
  CHECK(rc.reserve(1, &t)==CollectorStatus::Ok && t==1);
  std::uint64_t sentinel=88;
  CHECK(rc.reserve(2, &sentinel)==CollectorStatus::Saturated && sentinel==88);
  CHECK(rc.complete(t, 9)==CollectorStatus::Ok);
  CollectedResult out[1]={{99,99,ResultKind::Cancelled,999,99}};
  std::size_t n=88;
  CHECK(rc.drain_ready(nullptr,1,&n)==CollectorStatus::InvalidArgument && n==88);
  CHECK(rc.drain_ready(out,1,nullptr)==CollectorStatus::InvalidArgument && out[0].sequence==99);
  CHECK(rc.drain_ready(nullptr,0,&n)==CollectorStatus::Ok && n==0);
  CHECK(rc.counters().pending==1);
  CHECK(rc.drain_ready(out,1,&n)==CollectorStatus::Ok && n==1 && out[0].value==9);
}

void closed_collector_keeps_terminal_and_stale_classifications() {
  ResultCollector rc(2);std::uint64_t t=0;
  CHECK(rc.reserve(4,&t)==CollectorStatus::Ok);
  rc.close();rc.close();
  CHECK(rc.complete(t,12)==CollectorStatus::Ok);
  CHECK(rc.cancel(t)==CollectorStatus::AlreadyResolved);
  CollectedResult out[1];std::size_t n=0;
  CHECK(rc.drain_ready(out,1,&n)==CollectorStatus::Ok && n==1);
  CHECK(rc.complete(t,33)==CollectorStatus::StaleTicket);
  CHECK(rc.complete(t+1,33)==CollectorStatus::UnknownTicket);
  CHECK(rc.complete(0,33)==CollectorStatus::UnknownTicket);
  CHECK(rc.reserve(4,&t)==CollectorStatus::Closed && t==1);
  auto k=rc.counters();
  CHECK(k.closed && k.pending==0 && k.stale_tickets==1 && k.unknown_tickets==2 && k.repeat_resolutions==1);
}

const offline_test::TestCase kCases[] = {
    OFFLINE_TEST(invalid_capacity_refuses),
    OFFLINE_TEST(out_of_order_resolution_drains_in_submission_order),
    OFFLINE_TEST(repeat_resolution_is_refused_and_counted),
    OFFLINE_TEST(drained_and_unissued_tickets_are_distinct),
    OFFLINE_TEST(saturation_until_drained),
    OFFLINE_TEST(close_and_cancel_all_resolve_pending),
    OFFLINE_TEST(partial_drain_respects_cap),
    OFFLINE_TEST(concurrent_resolution_keeps_submission_order),
    OFFLINE_TEST(retired_slot_reuse_cannot_resolve_a_new_ticket),
    OFFLINE_TEST(invalid_outputs_and_zero_capacity_drain_are_transactional),
    OFFLINE_TEST(closed_collector_keeps_terminal_and_stale_classifications),
};

}  // namespace

int main() { return offline_test::run_all(kCases, sizeof kCases / sizeof kCases[0], "result_collector"); }
