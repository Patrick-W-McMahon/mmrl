#include "mmrl_offline/cancellable_ticket_queue.hpp"
#include "offline_test_harness.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <future>
#include <thread>
#include <vector>

using namespace mmrl_offline;
using S = QueueStatus;
using Q = CancellableTicketQueue;
using namespace std::chrono_literals;

namespace {
bool equal(QueueTicket a, QueueTicket b) { return a.sequence == b.sequence && a.attempt == b.attempt; }
bool waiters(Q& q, std::size_t push, std::size_t pop) {
  const auto end = Q::Clock::now() + 1s;
  do {
    QueueSnapshot data;
    if (q.snapshot(&data) == S::Ok && data.waiting_push == push && data.waiting_pop == pop) return true;
    std::this_thread::yield();
  } while (Q::Clock::now() < end);
  return false;
}
struct Reply { S status; QueueTicket ticket; };
auto start_pop(Q& q) {
  return std::async(std::launch::async, [&q] {
    QueueTicket out{99, 98};
    const auto status = q.pop_until(&out, Q::Clock::now() + 4s);
    return Reply{status, out};
  });
}
auto start_push(Q& q, QueueTicket t) {
  return std::async(std::launch::async, [&q,t] { return q.push_until(t,Q::Clock::now()+4s); });
}

void admission_and_refusal() {
  for (std::size_t capacity : {std::size_t{0}, kMaxTicketQueueCapacity + 1}) {
    Q q(capacity); QueueTicket out{99,98}; QueueSnapshot snap{QueueState::Closed,8,7,6};
    CHECK(q.status()==S::InvalidConfig);
    CHECK(q.try_push({1,1})==S::InvalidConfig);
    CHECK(q.try_pop(&out)==S::InvalidConfig); CHECK(equal(out,{99,98}));
    CHECK(q.snapshot(&snap)==S::InvalidConfig); CHECK(snap.size==8);
    CHECK(q.close()==S::InvalidConfig); CHECK(q.cancel()==S::InvalidConfig);
  }
  Q q(1); QueueTicket out{99,98};
  CHECK(q.status()==S::Ok); CHECK(q.try_push({0,1})==S::InvalidArgument);
  CHECK(q.try_push({1,0})==S::InvalidArgument); CHECK(q.try_pop(nullptr)==S::InvalidArgument);
  CHECK(q.pop_until(nullptr,Q::Clock::now())==S::InvalidArgument);
  CHECK(q.take_cancelled(nullptr)==S::InvalidArgument); CHECK(q.snapshot(nullptr)==S::InvalidArgument);
  CHECK(q.try_pop(&out)==S::WouldBlock); CHECK(equal(out,{99,98}));
  CHECK(q.take_cancelled(&out)==S::InvalidState); CHECK(equal(out,{99,98}));
}

void fifo_capacity_and_wrap() {
  Q q(3); QueueTicket out{};
  for (std::uint64_t i=1;i<=100;i+=3) {
    CHECK(q.try_push({i,2})==S::Ok); CHECK(q.try_push({i+1,3})==S::Ok); CHECK(q.try_push({i+2,4})==S::Ok);
    CHECK(q.try_push({999,7})==S::WouldBlock);
    CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{i,2}));
    CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{i+1,3}));
    CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{i+2,4}));
  }
  Q max(kMaxTicketQueueCapacity);
  for (std::size_t i=0;i<kMaxTicketQueueCapacity;++i) CHECK(max.try_push({i+1,1})==S::Ok);
  CHECK(max.try_push({999,1})==S::WouldBlock);
  for (std::size_t i=0;i<kMaxTicketQueueCapacity;++i) {
    CHECK(max.try_pop(&out)==S::Ok); CHECK(equal(out,{i+1,1}));
  }
}

void deadlines_and_unchanged_output() {
  Q q(1); QueueTicket out{99,98};
  CHECK(q.pop_until(&out,Q::Clock::now()+15ms)==S::Timeout); CHECK(equal(out,{99,98}));
  const auto unbounded=Q::Clock::time_point::max();
  CHECK(q.push_until({3,1},unbounded)==S::InvalidArgument);
  CHECK(q.try_pop(&out)==S::WouldBlock); CHECK(equal(out,{99,98}));
  CHECK(q.pop_until(&out,unbounded)==S::InvalidArgument); CHECK(equal(out,{99,98}));
  CHECK(q.try_push({4,1})==S::Ok);
  CHECK(q.pop_until(&out,unbounded)==S::InvalidArgument); CHECK(equal(out,{99,98}));
  CHECK(q.push_until({3,1},unbounded)==S::InvalidArgument);
  CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{4,1}));
  auto past=Q::Clock::now()-1ms;
  CHECK(q.push_until({5,1},past)==S::Ok);
  CHECK(q.push_until({6,1},Q::Clock::now()+15ms)==S::Timeout);
  CHECK(q.pop_until(&out,past)==S::Ok); CHECK(equal(out,{5,1}));
  QueueSnapshot s; CHECK(q.snapshot(&s)==S::Ok); CHECK(s.waiting_push==0 && s.waiting_pop==0 && s.size==0);
}

void push_wakes_waiting_consumer() {
  Q q(2); auto f=start_pop(q); CHECK(waiters(q,0,1));
  CHECK(q.try_push({7,9})==S::Ok);
  CHECK(f.wait_for(1s)==std::future_status::ready);
  const auto reply=f.get(); CHECK(reply.status==S::Ok); CHECK(equal(reply.ticket,{7,9}));
}

void pop_wakes_waiting_producer() {
  Q q(1); QueueTicket out{};
  CHECK(q.try_push({1,1})==S::Ok); auto f=start_push(q,{2,3}); CHECK(waiters(q,1,0));
  CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{1,1}));
  CHECK(f.wait_for(1s)==std::future_status::ready); CHECK(f.get()==S::Ok);
  CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{2,3}));
}

void close_wakes_all_consumers() {
  Q q(1); auto a=start_pop(q); auto b=start_pop(q); CHECK(waiters(q,0,2));
  CHECK(q.close()==S::Ok);
  CHECK(a.wait_for(1s)==std::future_status::ready); CHECK(b.wait_for(1s)==std::future_status::ready);
  for (auto* f : {&a,&b}) { const auto reply=f->get(); CHECK(reply.status==S::Closed); CHECK(equal(reply.ticket,{99,98})); }
  CHECK(q.close()==S::Ok); CHECK(q.try_push({1,1})==S::Closed);
}

void close_wakes_all_producers_and_drains() {
  Q q(2); QueueTicket out{};
  CHECK(q.try_push({1,2})==S::Ok); CHECK(q.try_push({2,3})==S::Ok);
  auto a=start_push(q,{3,4}); auto b=start_push(q,{4,5}); CHECK(waiters(q,2,0));
  CHECK(q.close()==S::Ok);
  CHECK(a.wait_for(1s)==std::future_status::ready); CHECK(b.wait_for(1s)==std::future_status::ready);
  CHECK(a.get()==S::Closed); CHECK(b.get()==S::Closed);
  CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{1,2}));
  CHECK(q.pop_until(&out,Q::Clock::now())==S::Ok); CHECK(equal(out,{2,3}));
  CHECK(q.try_pop(&out)==S::Closed); CHECK(equal(out,{2,3}));
}

void cancel_wakes_all_consumers() {
  Q q(1); auto a=start_pop(q); auto b=start_pop(q); CHECK(waiters(q,0,2));
  CHECK(q.cancel()==S::Ok);
  CHECK(a.wait_for(1s)==std::future_status::ready); CHECK(b.wait_for(1s)==std::future_status::ready);
  for (auto* f : {&a,&b}) { const auto reply=f->get(); CHECK(reply.status==S::Cancelled); CHECK(equal(reply.ticket,{99,98})); }
  CHECK(q.close()==S::Ok); CHECK(q.try_push({1,1})==S::Cancelled);
}

void cancel_wakes_all_producers_retains_pending() {
  Q q(2); QueueTicket out{99,98};
  CHECK(q.try_push({1,2})==S::Ok); CHECK(q.try_push({2,3})==S::Ok);
  auto a=start_push(q,{3,4}); auto b=start_push(q,{4,5}); CHECK(waiters(q,2,0));
  CHECK(q.cancel()==S::Ok);
  CHECK(a.wait_for(1s)==std::future_status::ready); CHECK(b.wait_for(1s)==std::future_status::ready);
  CHECK(a.get()==S::Cancelled); CHECK(b.get()==S::Cancelled);
  CHECK(q.try_pop(&out)==S::Cancelled); CHECK(equal(out,{99,98}));
  CHECK(q.take_cancelled(&out)==S::Ok); CHECK(equal(out,{1,2}));
  CHECK(q.cancel()==S::Ok); CHECK(q.take_cancelled(&out)==S::Ok); CHECK(equal(out,{2,3}));
  CHECK(q.take_cancelled(&out)==S::WouldBlock); CHECK(equal(out,{2,3}));
  QueueSnapshot s; CHECK(q.snapshot(&s)==S::Ok); CHECK(s.state==QueueState::Cancelled && s.size==0);
}

void cancel_dominates_graceful_close() {
  Q q(3); QueueTicket out{};
  CHECK(q.try_push({1,1})==S::Ok); CHECK(q.try_push({2,1})==S::Ok);
  CHECK(q.close()==S::Ok); CHECK(q.try_pop(&out)==S::Ok); CHECK(equal(out,{1,1}));
  CHECK(q.cancel()==S::Ok); CHECK(q.close()==S::Ok);
  CHECK(q.pop_until(&out,Q::Clock::now())==S::Cancelled); CHECK(equal(out,{1,1}));
  CHECK(q.take_cancelled(&out)==S::Ok); CHECK(equal(out,{2,1})); CHECK(q.take_cancelled(&out)==S::WouldBlock);
}

void bounded_concurrent_delivery() {
  constexpr std::size_t producers=4, per=200, total=producers*per;
  Q q(7);
  std::array<std::atomic<unsigned>,total> counts{};
  for (auto& c:counts) c.store(0);
  std::vector<std::future<bool>> consumers, senders;
  for (std::size_t i=0;i<4;++i) consumers.push_back(std::async(std::launch::async,[&] {
    QueueTicket out{};
    for (;;) {
      const auto s=q.pop_until(&out,Q::Clock::now()+2s);
      if (s==S::Closed) return true;
      if (s!=S::Ok || out.sequence<1 || out.sequence>total || out.attempt!=out.sequence*3) return false;
      ++counts[out.sequence-1];
    }
  }));
  for (std::size_t i=0;i<producers;++i) senders.push_back(std::async(std::launch::async,[&,i] {
    for (std::size_t j=0;j<per;++j) {
      const auto sequence=i*per+j+1;
      if(q.push_until({sequence,sequence*3},Q::Clock::now()+2s)!=S::Ok) return false;
    }
    return true;
  }));
  for(auto& f:senders) CHECK(f.get());
  CHECK(q.close()==S::Ok);
  for(auto& f:consumers) CHECK(f.get());
  for(const auto& c:counts) CHECK(c.load()==1);
  QueueSnapshot s; CHECK(q.snapshot(&s)==S::Ok);
  CHECK(s.state==QueueState::Closed && s.size==0 && s.waiting_push==0 && s.waiting_pop==0);
}
}
int main(int argc, char** argv) {
  const offline_test::TestCase cases[]{
    OFFLINE_TEST(admission_and_refusal),OFFLINE_TEST(fifo_capacity_and_wrap),
    OFFLINE_TEST(deadlines_and_unchanged_output),OFFLINE_TEST(push_wakes_waiting_consumer),
    OFFLINE_TEST(pop_wakes_waiting_producer),OFFLINE_TEST(close_wakes_all_consumers),
    OFFLINE_TEST(close_wakes_all_producers_and_drains),OFFLINE_TEST(cancel_wakes_all_consumers),
    OFFLINE_TEST(cancel_wakes_all_producers_retains_pending),OFFLINE_TEST(cancel_dominates_graceful_close),
    OFFLINE_TEST(bounded_concurrent_delivery)
  };
  if (argc == 2) {
    for (const auto& one : cases)
      if (std::strcmp(argv[1],one.name)==0) return offline_test::run_all(&one,1,"cancellable_ticket_queue");
    return 2;
  }
  if (argc != 1) return 2;
  return offline_test::run_all(cases,sizeof(cases)/sizeof(cases[0]),"cancellable_ticket_queue");
}
