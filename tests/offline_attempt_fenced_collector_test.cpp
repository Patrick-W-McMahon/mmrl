// Synthetic offline queue/result coordination only; no I/O or scheduler.
#include "mmrl_offline/result_collector.hpp"
#include "mmrl_offline/cancellable_ticket_queue.hpp"
#include "offline_test_harness.hpp"
#include <array>
#include <atomic>
#include <thread>
#include <limits>

using namespace mmrl_offline;
using S=CollectorStatus;
using Q=QueueStatus;
namespace {
bool same(QueueTicket a,QueueTicket b){return a.sequence==b.sequence&&a.attempt==b.attempt;}

void opt_in_and_legacy_contract_are_independent(){
  ResultCollector rc(2);QueueTicket sentinel{99,98};std::uint64_t legacy=77;
  CHECK(rc.reserve_attempt(1,0,&sentinel)==S::InvalidArgument&&same(sentinel,{99,98}));
  CHECK(rc.reserve_attempt(1,kMaxCollectorAttempts+1,&sentinel)==S::InvalidArgument&&same(sentinel,{99,98}));
  CHECK(rc.reserve_attempt(1,1,nullptr)==S::InvalidArgument);
  CHECK(rc.reserve(1,&legacy)==S::Ok&&legacy==1);
  QueueTicket guarded;CHECK(rc.reserve_attempt(2,3,&guarded)==S::Ok&&same(guarded,{2,1}));
  CHECK(rc.reserve_attempt(3,1,&sentinel)==S::Saturated&&same(sentinel,{99,98}));
  CHECK(rc.complete_attempt({legacy,1},12)==S::AttemptNotEnabled);
  CHECK(rc.fail_attempt({legacy,1},-9)==S::AttemptNotEnabled);
  CHECK(rc.cancel_attempt({legacy,1})==S::AttemptNotEnabled);
  CHECK(rc.retry_attempt({legacy,1},&sentinel)==S::AttemptNotEnabled&&same(sentinel,{99,98}));
  CHECK(rc.complete(guarded.sequence,91)==S::AttemptRequired);
  CHECK(rc.fail(guarded.sequence,-3)==S::AttemptRequired);
  CHECK(rc.cancel(guarded.sequence)==S::AttemptRequired);
  CHECK(rc.complete(legacy,11)==S::Ok);
  CHECK(rc.complete_attempt(guarded,22)==S::Ok);
  std::array<CollectedResult,2> out{};std::size_t count=99;
  CHECK(rc.drain_ready(out.data(),out.size(),&count)==S::Ok&&count==2);
  CHECK(out[0].attempt==0&&out[0].value==11&&out[1].attempt==1&&out[1].value==22);
  const auto c=rc.counters();CHECK(c.attempt_required==3&&c.attempt_not_enabled==4&&c.completed==2);
}

void stale_report_cannot_resolve_new_attempt(){
  ResultCollector rc(1);QueueTicket first,next,unchanged{99,98};
  CHECK(rc.reserve_attempt(17,4,&first)==S::Ok);
  CHECK(rc.retry_attempt(first,&next)==S::Ok&&same(next,{first.sequence,2}));
  CHECK(rc.complete_attempt(first,777)==S::StaleAttempt);
  CHECK(rc.fail_attempt(first,-7)==S::StaleAttempt);
  CHECK(rc.cancel_attempt(first)==S::StaleAttempt);
  CHECK(rc.retry_attempt(first,&unchanged)==S::StaleAttempt&&same(unchanged,{99,98}));
  CHECK(rc.complete_attempt({next.sequence,3},999)==S::UnknownAttempt);
  CHECK(rc.retry_attempt({next.sequence,3},&unchanged)==S::UnknownAttempt&&same(unchanged,{99,98}));
  CHECK(rc.complete_attempt({next.sequence,0},7)==S::InvalidArgument);
  CHECK(rc.retry_attempt(next,nullptr)==S::InvalidArgument);
  CollectedResult result{99,99,ResultKind::Cancelled,999,99};std::size_t n=88;
  CHECK(rc.drain_ready(&result,1,&n)==S::Ok&&n==0&&result.sequence==99);
  CHECK(rc.complete_attempt(next,42)==S::Ok);
  CHECK(rc.complete_attempt(first,666)==S::StaleAttempt);
  CHECK(rc.complete_attempt(next,666)==S::AlreadyResolved);
  CHECK(rc.retry_attempt(next,&unchanged)==S::AlreadyResolved&&same(unchanged,{99,98}));
  CHECK(rc.drain_ready(&result,1,&n)==S::Ok&&n==1&&result.sequence==next.sequence&&result.attempt==2&&result.value==42);
  CHECK(result.submitter_tag==17&&result.kind==ResultKind::Completed&&result.error_code==0);
  const auto c=rc.counters();
  CHECK(c.retries==1&&c.stale_attempts==5&&c.unknown_attempts==2&&c.repeat_resolutions==1&&c.retry_terminal==1&&c.completed==1);
}

void exact_attempt_limit_and_closed_pending_retry(){
  ResultCollector rc(1);QueueTicket t;CHECK(rc.reserve_attempt(1,kMaxCollectorAttempts,&t)==S::Ok);
  rc.close();QueueTicket out{99,98};
  CHECK(rc.reserve_attempt(2,1,&out)==S::Closed&&same(out,{99,98}));
  for(std::uint32_t i=1;i<kMaxCollectorAttempts;++i){
    CHECK(t.attempt==i);CHECK(rc.retry_attempt(t,&t)==S::Ok);
  }
  CHECK(t.attempt==kMaxCollectorAttempts);
  CHECK(rc.retry_attempt(t,&out)==S::AttemptsExhausted&&same(out,{99,98}));
  CHECK(rc.retry_attempt(t,&out)==S::AttemptsExhausted&&same(out,{99,98}));
  CHECK(rc.fail_attempt(t,-42)==S::Ok);
  CollectedResult r;std::size_t n=0;
  CHECK(rc.drain_ready(&r,1,&n)==S::Ok&&n==1&&r.attempt==kMaxCollectorAttempts&&r.error_code==-42&&r.value==0);
  CHECK(rc.counters().retries==kMaxCollectorAttempts-1&&rc.counters().attempts_exhausted==2);
}

void submission_order_and_slot_reuse_are_preserved(){
  ResultCollector rc(2);QueueTicket a,b,c{99,98};
  CHECK(rc.reserve_attempt(1,3,&a)==S::Ok);CHECK(rc.reserve_attempt(2,3,&b)==S::Ok);
  CHECK(rc.retry_attempt(a,&a)==S::Ok);
  CHECK(rc.complete_attempt(b,2)==S::Ok);
  CollectedResult r[2];std::size_t n=88;
  CHECK(rc.drain_ready(r,2,&n)==S::Ok&&n==0);
  CHECK(rc.reserve_attempt(3,1,&c)==S::Saturated&&same(c,{99,98}));
  CHECK(rc.fail_attempt(a,-3)==S::Ok);
  CHECK(rc.drain_ready(r,1,&n)==S::Ok&&n==1&&r[0].sequence==a.sequence&&r[0].attempt==2&&r[0].error_code==-3);
  CHECK(rc.reserve_attempt(3,1,&c)==S::Ok&&c.sequence>b.sequence&&c.attempt==1);
  CHECK(rc.complete_attempt(a,55)==S::StaleTicket);
  CHECK(rc.retry_attempt(a,&a)==S::StaleTicket);
  CHECK(rc.complete_attempt({c.sequence,c.attempt+1},333)==S::UnknownAttempt);
  CHECK(rc.cancel_attempt(c)==S::Ok);
  CHECK(rc.drain_ready(r,2,&n)==S::Ok&&n==2&&r[0].sequence==b.sequence&&r[1].sequence==c.sequence);
  CHECK(r[0].attempt==1&&r[0].value==2&&r[1].attempt==1&&r[1].kind==ResultKind::Cancelled&&r[1].value==0&&r[1].error_code==0);
  CHECK(rc.counters().stale_tickets==2);
}

void queue_retry_never_reuses_or_rolls_back_ordinal(){
  ResultCollector rc(1);CancellableTicketQueue queue(1);QueueTicket first,next,popped;
  CHECK(rc.reserve_attempt(10,3,&first)==S::Ok);CHECK(queue.try_push(first)==Q::Ok);
  CHECK(rc.retry_attempt(first,&next)==S::Ok&&next.attempt==2);
  CHECK(queue.try_push(next)==Q::WouldBlock);
  CHECK(queue.try_pop(&popped)==Q::Ok&&same(popped,first));
  CHECK(rc.complete_attempt(popped,999)==S::StaleAttempt);
  CHECK(queue.try_push(next)==Q::Ok);
  CHECK(queue.try_pop(&popped)==Q::Ok&&same(popped,next));
  CHECK(rc.complete_attempt(popped,15)==S::Ok);
  CollectedResult r;std::size_t n=0;
  CHECK(rc.drain_ready(&r,1,&n)==S::Ok&&n==1&&r.value==15&&r.attempt==2);
}

void owner_cancel_all_is_explicit_and_retains_active_ordinal(){
  ResultCollector rc(3);CancellableTicketQueue queue(3);QueueTicket a,b;
  std::uint64_t legacy=0;
  CHECK(rc.reserve_attempt(1,4,&a)==S::Ok);CHECK(rc.retry_attempt(a,&a)==S::Ok);
  CHECK(rc.reserve_attempt(2,2,&b)==S::Ok);CHECK(rc.reserve(3,&legacy)==S::Ok);
  CHECK(queue.try_push(a)==Q::Ok);CHECK(queue.try_push(b)==Q::Ok);
  CHECK(queue.cancel()==Q::Ok);
  CollectedResult r[3];std::size_t n=0;
  CHECK(rc.drain_ready(r,3,&n)==S::Ok&&n==0&&rc.counters().pending==3);
  QueueTicket recovered;CHECK(queue.take_cancelled(&recovered)==Q::Ok&&same(recovered,a));
  CHECK(rc.cancel_attempt(recovered)==S::Ok);
  CHECK(rc.cancel_all()==2);CHECK(rc.cancel_all()==0);
  CHECK(rc.retry_attempt(b,&b)==S::AlreadyResolved);
  CHECK(rc.drain_ready(r,3,&n)==S::Ok&&n==3);
  CHECK(r[0].attempt==2&&r[1].attempt==1&&r[2].attempt==0);
  CHECK(r[0].kind==ResultKind::Cancelled&&r[1].kind==ResultKind::Cancelled&&r[2].kind==ResultKind::Cancelled);
}

void concurrent_retry_and_completion_are_one_atomic_decision(){
  for(int iteration=0;iteration<128;++iteration){
    ResultCollector rc(1);QueueTicket first,next{99,98};
    CHECK(rc.reserve_attempt(1,3,&first)==S::Ok);
    std::atomic<unsigned> ready{0};std::atomic<bool> go{false};
    S retry=S::SystemError,finish=S::SystemError;
    std::thread a([&]{++ready;while(!go.load())std::this_thread::yield();retry=rc.retry_attempt(first,&next);});
    std::thread b([&]{++ready;while(!go.load())std::this_thread::yield();finish=rc.complete_attempt(first,17);});
    while(ready.load()!=2) { std::this_thread::yield(); }
    go.store(true);
    a.join();b.join();
    if(retry==S::Ok){CHECK(finish==S::StaleAttempt&&next.attempt==2);CHECK(rc.complete_attempt(next,23)==S::Ok);}
    else {CHECK(retry==S::AlreadyResolved&&finish==S::Ok&&same(next,{99,98}));}
    CollectedResult r;std::size_t n=0;CHECK(rc.drain_ready(&r,1,&n)==S::Ok&&n==1);
    CHECK((retry==S::Ok&&r.attempt==2&&r.value==23)||(retry==S::AlreadyResolved&&r.attempt==1&&r.value==17));
  }
}

void competing_retry_requests_issue_only_one_new_ticket(){
  ResultCollector rc(1);QueueTicket first,a{99,98},b{88,87};CHECK(rc.reserve_attempt(1,3,&first)==S::Ok);
  S x=S::SystemError,y=S::SystemError;
  std::thread one([&]{x=rc.retry_attempt(first,&a);});std::thread two([&]{y=rc.retry_attempt(first,&b);});
  one.join();two.join();
  bool firstWins=x==S::Ok&&y==S::StaleAttempt&&same(b,{88,87});
  bool secondWins=y==S::Ok&&x==S::StaleAttempt&&same(a,{99,98});CHECK(firstWins||secondWins);
  auto next=firstWins?a:b;CHECK(next.attempt==2&&next.sequence==first.sequence);
  CHECK(rc.complete_attempt(next,9)==S::Ok&&rc.counters().retries==1);
}
}
int main(){
  const offline_test::TestCase cases[]{
    OFFLINE_TEST(opt_in_and_legacy_contract_are_independent),OFFLINE_TEST(stale_report_cannot_resolve_new_attempt),
    OFFLINE_TEST(exact_attempt_limit_and_closed_pending_retry),OFFLINE_TEST(submission_order_and_slot_reuse_are_preserved),
    OFFLINE_TEST(queue_retry_never_reuses_or_rolls_back_ordinal),OFFLINE_TEST(owner_cancel_all_is_explicit_and_retains_active_ordinal),
    OFFLINE_TEST(concurrent_retry_and_completion_are_one_atomic_decision),OFFLINE_TEST(competing_retry_requests_issue_only_one_new_ticket)
  };
  return offline_test::run_all(cases,sizeof(cases)/sizeof(cases[0]),"attempt_fenced_collector");
}
