// Direct integration contract of the existing isolated numeric modules;
// a finite synthetic fixture, not a coordinator, scheduler, or runtime path.
#include "offline_test_harness.hpp"
#include "mmrl_offline/terminal_ack_ledger.hpp"
#include "mmrl_offline/result_collector.hpp"
#include "mmrl_offline/retiring_lease_ledger.hpp"
#include <array>
#include <cstdint>
using namespace mmrl_offline;
namespace {
using A=TerminalAckOutcome;using K=ResultKind;using C=CollectorStatus;using L=RetiringLeaseStatus;
bool same_record(const TerminalAckRecord& r,const CollectedResult& c){
  return r.acknowledged&&r.job_id==c.submitter_tag&&r.kind==c.kind&&r.value==c.value&&r.error_code==c.error_code;
}
void canonical_fields_are_exactly_collector_representation(){
  TerminalAckLedger a;TerminalAckRecord r;
  CHECK(a.expect(1)==A::Accepted);CHECK(a.expect(2)==A::Accepted);CHECK(a.expect(3)==A::Accepted);
  CHECK(a.acknowledge_collector_result(1,K::Completed,99,42)==A::Accepted);
  CHECK(a.acknowledge_collector_result(1,K::Completed,99,-7)==A::Duplicate);
  CHECK(a.acknowledge_collector_result(1,K::Completed,98,0)==A::Conflicting);
  CHECK(a.record(1,&r)&&r.kind==K::Completed&&r.value==99&&r.error_code==0);
  CHECK(a.acknowledge_collector_result(2,K::Failed,88,-3)==A::Accepted);
  CHECK(a.acknowledge_collector_result(2,K::Failed,123,-3)==A::Duplicate);
  CHECK(a.acknowledge_collector_result(2,K::Failed,0,-4)==A::Conflicting);
  CHECK(a.record(2,&r)&&r.kind==K::Failed&&r.value==0&&r.error_code==-3);
  CHECK(a.acknowledge_collector_result(3,K::Cancelled,99,3)==A::Accepted);
  CHECK(a.acknowledge_collector_result(3,K::Cancelled,7,2)==A::Duplicate);
  CHECK(a.acknowledge_collector_result(3,K::Completed,0,0)==A::Conflicting);
  CHECK(a.record(3,&r)&&r.kind==K::Cancelled&&r.value==0&&r.error_code==0);
  CHECK(a.counters().accepted==3&&a.counters().duplicates==3&&a.counters().conflicting==3);
}
void raw_tuple_behavior_is_unchanged(){
  TerminalAckLedger a;TerminalAckRecord r;
  CHECK(a.expect(1)==A::Accepted);
  CHECK(a.acknowledge(1,K::Cancelled,77,-8)==A::Accepted);
  CHECK(a.acknowledge(1,K::Cancelled,77,-8)==A::Duplicate);
  CHECK(a.acknowledge(1,K::Cancelled,77,-9)==A::Conflicting);
  CHECK(a.record(1,&r)&&r.value==77&&r.error_code==-8);
}
void wrapper_preserves_unknown_stale_invalid_pending_precedence(){
  TerminalAckLedger a;constexpr auto invalid=static_cast<K>(255);
  CHECK(a.acknowledge_collector_result(1,invalid,5,9)==A::UnknownJob);
  CHECK(a.expect(1)==A::Accepted);
  CHECK(a.acknowledge_collector_result(1,invalid,5,9)==A::InvalidArgument);
  CHECK(a.acknowledge_collector_result(1,K::Pending,5,9)==A::NotTerminal);
  CHECK(a.cleanup(1)==A::NotAcknowledged);
  CHECK(a.acknowledge_collector_result(1,K::Cancelled,5,9)==A::Accepted);
  CHECK(a.cleanup(1)==A::Accepted);
  CHECK(a.acknowledge_collector_result(1,invalid,5,9)==A::AfterCleanup);
  CHECK(a.acknowledge_collector_result(1,K::Pending,5,9)==A::AfterCleanup);
  auto x=a.counters();CHECK(x.unknown_job==1&&x.invalid_kind==1&&x.not_terminal==1&&x.early_cleanups==1&&x.after_cleanup==2);
}
void duplicate_admission_rolls_back_without_generation_loss(){
  TerminalAckLedger a;RetiringLeaseLedger leases({1,1,1});
  CHECK(a.expect(41)==A::Accepted);
  for(unsigned i=0;i<3;++i){
    RetiringLease provisional;
    CHECK(leases.reserve(41,1,&provisional)==L::Ok);
    CHECK(provisional.provisional()&&provisional.generation()==0);
    CHECK(a.expect(41)==A::Duplicate);
    CHECK(provisional.rollback()==L::Ok);
  }
  CHECK(!leases.slot_retired(0));
  RetiringLease accepted;
  CHECK(leases.reserve(42,1,&accepted)==L::Ok);
  CHECK(a.expect(42)==A::Accepted);
  CHECK(accepted.commit()==L::Ok&&accepted.generation()==1);
  CHECK(a.acknowledge_collector_result(42,K::Cancelled,17,44)==A::Accepted);
  CHECK(accepted.release()==L::Ok&&leases.slot_retired(0));
  CHECK(a.cleanup(42)==A::Accepted);
  CHECK(leases.counters().provisional_rolled_back==3&&leases.counters().acquired==1&&leases.counters().released==1);
}
void ordered_collection_and_exact_once_lease_release(){
  TerminalAckLedger a;ResultCollector collector(2);RetiringLeaseLedger leases({2,2,3});
  RetiringLease first,second;
  std::uint64_t t1=0,t2=0;
  CHECK(collector.reserve(101,&t1)==C::Ok&&collector.reserve(102,&t2)==C::Ok&&t1<t2);
  CHECK(leases.reserve(101,1,&first)==L::Ok&&a.expect(101)==A::Accepted&&first.commit()==L::Ok);
  CHECK(leases.reserve(102,1,&second)==L::Ok&&a.expect(102)==A::Accepted&&second.commit()==L::Ok);
  const auto slot2=second.slot();const auto gen2=second.generation();
  auto terminal=a.acknowledge_collector_result(102,K::Failed,900,-7);
  CHECK(terminal==A::Accepted);
  if(terminal==A::Accepted){CHECK(collector.fail(t2,-7)==C::Ok);CHECK(second.release()==L::Ok);}
  terminal=a.acknowledge_collector_result(102,K::Failed,901,-7);
  CHECK(terminal==A::Duplicate&&leases.counters().released==1);
  CHECK(a.acknowledge_collector_result(102,K::Failed,0,-8)==A::Conflicting);
  CHECK(leases.counters().released==1&&first.held());
  std::array<CollectedResult,2> out{};std::size_t count=99;
  CHECK(collector.drain_ready(out.data(),out.size(),&count)==C::Ok&&count==0);
  terminal=a.acknowledge_collector_result(101,K::Completed,22,-8);
  CHECK(terminal==A::Accepted);
  if(terminal==A::Accepted){CHECK(collector.complete(t1,22)==C::Ok);CHECK(first.release()==L::Ok);}
  CHECK(collector.drain_ready(out.data(),out.size(),&count)==C::Ok&&count==2);
  TerminalAckRecord r1,r2;
  CHECK(a.record(101,&r1)&&a.record(102,&r2)&&same_record(r1,out[0])&&same_record(r2,out[1]));
  CHECK(out[0].sequence==t1&&out[1].sequence==t2);
  CHECK(a.cleanup(101)==A::Accepted&&a.cleanup(102)==A::Accepted);
  CHECK(a.acknowledge_collector_result(102,K::Failed,5,-7)==A::AfterCleanup);
  CHECK(collector.fail(t2,-7)==C::StaleTicket);
  // Deterministic lowest free slot; reserve first slot then re-use second.
  RetiringLease third,fourth;
  CHECK(leases.acquire(103,1,&third)==L::Ok&&leases.acquire(104,1,&fourth)==L::Ok);
  CHECK(fourth.slot()==slot2&&fourth.generation()==gen2+1);
  CHECK(leases.release_by_id(slot2,gen2)==L::StaleLease);
  CHECK(leases.slot_matches(fourth.slot(),fourth.generation()));
  CHECK(leases.counters().released==2&&leases.counters().outstanding==2);
  CHECK(third.release()==L::Ok&&fourth.release()==L::Ok);
}
void canonical_acknowledgment_has_no_implicit_cross_object_effect(){
  TerminalAckLedger a;RetiringLeaseLedger leases({1,1,2});ResultCollector collector(1);
  RetiringLease handle;std::uint64_t ticket=0;
  CHECK(a.expect(7)==A::Accepted&&leases.acquire(7,1,&handle)==L::Ok&&collector.reserve(7,&ticket)==C::Ok);
  CHECK(a.acknowledge_collector_result(7,K::Cancelled,17,4)==A::Accepted);
  CHECK(handle.held()&&leases.counters().outstanding==1&&collector.counters().pending==1);
  CollectedResult out{};std::size_t count=10;
  CHECK(collector.drain_ready(&out,1,&count)==C::Ok&&count==0);
  // Explicit caller-owned ordered effects; no cross-lock transaction implied.
  CHECK(collector.cancel(ticket)==C::Ok&&handle.release()==L::Ok);
  CHECK(collector.drain_ready(&out,1,&count)==C::Ok&&count==1);
  TerminalAckRecord r;CHECK(a.record(7,&r)&&same_record(r,out));
  CHECK(a.cleanup(7)==A::Accepted&&leases.counters().outstanding==0);
}
}
int main(){
 const offline_test::TestCase cases[]={
 OFFLINE_TEST(canonical_fields_are_exactly_collector_representation),
 OFFLINE_TEST(raw_tuple_behavior_is_unchanged),
 OFFLINE_TEST(wrapper_preserves_unknown_stale_invalid_pending_precedence),
 OFFLINE_TEST(duplicate_admission_rolls_back_without_generation_loss),
 OFFLINE_TEST(ordered_collection_and_exact_once_lease_release),
 OFFLINE_TEST(canonical_acknowledgment_has_no_implicit_cross_object_effect)};
 return offline_test::run_all(cases,sizeof cases/sizeof cases[0],"terminal_lease_integration");
}
