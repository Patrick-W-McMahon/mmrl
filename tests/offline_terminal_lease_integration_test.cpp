// Direct integration contract of the existing isolated numeric modules;
// a finite synthetic fixture, not a coordinator, scheduler, or runtime path.
#include "offline_test_harness.hpp"
#include "mmrl_offline/terminal_ack_ledger.hpp"
#include "mmrl_offline/result_collector.hpp"
#include "mmrl_offline/retiring_lease_ledger.hpp"
#include <array>
#include <cstdint>
#include <limits>
#include "mmrl_offline/cancellable_ticket_queue.hpp"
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
void bound_projection_uses_owner_drained_terminal_after_retry(){
  TerminalAckLedger a;ResultCollector collector(2);RetiringLeaseLedger leases({2,2,3});
  RetiringLease first,second;CancellableTicketQueue queue(2);
  QueueTicket old,current,other,popped;
  CHECK(collector.reserve_attempt(101,3,&old)==C::Ok);
  CHECK(collector.reserve_attempt(102,3,&other)==C::Ok);
  CHECK(a.expect_collected(101,old.sequence)==A::Accepted);
  CHECK(a.expect_collected(102,other.sequence)==A::Accepted);
  CHECK(leases.acquire(101,1,&first)==L::Ok&&leases.acquire(102,1,&second)==L::Ok);
  CHECK(queue.try_push(old)==QueueStatus::Ok);
  CHECK(collector.retry_attempt(old,&current)==C::Ok);
  CHECK(queue.try_push(other)==QueueStatus::Ok);
  CHECK(queue.try_pop(&popped)==QueueStatus::Ok&&popped.attempt==old.attempt);
  CHECK(a.acknowledge_collector_result(101,K::Completed,777,0)==A::ProjectionRequired);
  CHECK(a.acknowledge(101,K::Cancelled,0,0)==A::ProjectionRequired);
  CHECK(collector.complete_attempt(popped,777)==C::StaleAttempt);
  CHECK(collector.complete_attempt(other,22)==C::Ok);
  CollectedResult out[2]{};std::size_t n=99;
  CHECK(collector.drain_ready(out,2,&n)==C::Ok&&n==0);
  CHECK(!a.all_acknowledged()&&leases.counters().outstanding==2);
  CHECK(queue.try_push(current)==QueueStatus::Ok);
  CHECK(queue.try_pop(&popped)==QueueStatus::Ok&&popped.sequence==other.sequence);
  CHECK(queue.try_pop(&popped)==QueueStatus::Ok&&popped.attempt==current.attempt);
  CHECK(collector.complete_attempt(popped,42)==C::Ok);
  CHECK(collector.drain_ready(out,2,&n)==C::Ok&&n==2);
  CHECK(out[0].sequence==old.sequence&&out[0].attempt==2&&out[0].value==42);
  CHECK(a.acknowledge_drained_result(out[0])==A::Accepted);
  CHECK(a.acknowledge_drained_result(out[0])==A::Duplicate);
  CHECK(first.release()==L::Ok);
  CHECK(a.cleanup(101)==A::Accepted);
  CHECK(a.acknowledge_drained_result(out[0])==A::AfterCleanup);
  CHECK(a.acknowledge_drained_result(out[1])==A::Accepted);
  CHECK(second.release()==L::Ok&&a.cleanup(102)==A::Accepted);
  TerminalAckRecord r;
  CHECK(a.record(101,&r)&&r.cleaned_up&&same_record(r,out[0])&&r.collector_sequence==old.sequence&&r.collector_attempt==2);
  CHECK(a.record(102,&r)&&r.cleaned_up&&same_record(r,out[1]));
  CHECK(leases.counters().released==2&&a.all_acknowledged());
}
void binding_refuses_identity_mismatches_and_legacy_bypasses(){
  TerminalAckLedger a;TerminalAckRecord out;
  CHECK(a.expect_collected(1,0)==A::InvalidArgument);
  CHECK(a.expect_collected(0,5)==A::InvalidArgument);
  CHECK(a.expect_collected(1,5)==A::Accepted);
  CHECK(a.expect_collected(1,5)==A::Duplicate);
  CHECK(a.expect_collected(1,6)==A::Conflicting);
  CHECK(a.expect_collected(2,5)==A::Conflicting);
  CHECK(a.expect(3)==A::Accepted);
  CHECK(a.expect_collected(3,7)==A::Conflicting);
  CHECK(a.acknowledge_collector_result(1,K::Completed,12,0)==A::ProjectionRequired);
  CHECK(a.acknowledge_drained_result({5,3,K::Completed,12,0,1})==A::ProjectionNotEnabled);
  CHECK(a.acknowledge_drained_result({5,2,K::Completed,12,0,1})==A::UnknownJob);
  CHECK(a.acknowledge_drained_result({6,1,K::Completed,12,0,1})==A::SequenceMismatch);
  CHECK(a.acknowledge_drained_result({0,1,K::Completed,12,0,1})==A::SequenceMismatch);
  const auto aliased=(std::uint64_t{1}<<32)+1;
  CHECK(a.acknowledge_drained_result({5,aliased,K::Completed,12,0,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,0,K::Completed,12,0,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,1,K::Completed,12,-2,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,1,K::Failed,12,-2,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,1,K::Cancelled,12,0,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,1,K::Pending,0,0,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,1,static_cast<K>(255),0,0,1})==A::InvalidProjection);
  CHECK(a.acknowledge_drained_result({5,1,K::Completed,12,0,kMaxCollectorAttempts+1})==A::InvalidProjection);
  CHECK(a.record(1,&out)&&!out.acknowledged&&out.collector_sequence==5&&out.collector_attempt==0);
  const CollectedResult result{5,1,K::Completed,12,0,2};
  CHECK(a.acknowledge_drained_result(result)==A::Accepted);
  CHECK(a.acknowledge_drained_result(result)==A::Duplicate);
  CHECK(a.acknowledge_drained_result({5,1,K::Completed,12,0,1})==A::Conflicting);
  CHECK(a.acknowledge_drained_result({5,1,K::Completed,13,0,2})==A::Conflicting);
  CHECK(a.record(1,&out)&&out.collector_attempt==2&&out.value==12);
  CHECK(a.acknowledge(3,K::Cancelled,9,8)==A::Accepted);
  CHECK(a.record(3,&out)&&out.collector_sequence==0&&out.collector_attempt==0&&out.value==9&&out.error_code==8);
  CHECK(a.cleanup(1)==A::Accepted);
  CHECK(a.acknowledge_drained_result({6,1,K::Pending,0,0,0})==A::AfterCleanup);
  CHECK(a.acknowledge(1,K::Pending,0,0)==A::AfterCleanup);
  CHECK(a.expect_collected(2,5)==A::Conflicting);
  auto c=a.counters();
  CHECK(c.binding_conflicts==4&&c.invalid_expect==2&&c.sequence_mismatch==2&&c.projection_required==1&&c.projection_not_enabled==1&&c.invalid_projection==8&&c.after_cleanup==2);
}
void legacy_drained_owner_result_and_capacity_are_supported(){
  TerminalAckLedger a;ResultCollector collector(2);
  const auto job=(std::numeric_limits<std::uint32_t>::max)();std::uint64_t ticket=0;
  CHECK(collector.reserve(job,&ticket)==C::Ok&&a.expect_collected(job,ticket)==A::Accepted);
  CHECK(collector.cancel(ticket)==C::Ok);
  CollectedResult result;std::size_t n=0;
  CHECK(collector.drain_ready(&result,1,&n)==C::Ok&&n==1&&result.attempt==0);
  CHECK(a.acknowledge_drained_result(result)==A::Accepted);
  TerminalAckRecord record;
  CHECK(a.record(job,&record)&&record.collector_attempt==0&&record.kind==K::Cancelled);
  for(std::uint32_t j=1;j<kMaxTerminalAckJobs;++j) {
    CHECK(a.expect_collected(j,static_cast<std::uint64_t>(j)+1)==A::Accepted);
  }
  CHECK(a.expect_collected(100,100)==A::Full);
  CHECK(a.cleanup(job)==A::Accepted);
  CHECK(a.expect_collected(100,ticket)==A::Conflicting);
  CHECK(a.registered()==kMaxTerminalAckJobs);
}
}
int main(){
 const offline_test::TestCase cases[]={
 OFFLINE_TEST(canonical_fields_are_exactly_collector_representation),
 OFFLINE_TEST(raw_tuple_behavior_is_unchanged),
 OFFLINE_TEST(wrapper_preserves_unknown_stale_invalid_pending_precedence),
 OFFLINE_TEST(duplicate_admission_rolls_back_without_generation_loss),
 OFFLINE_TEST(ordered_collection_and_exact_once_lease_release),
 OFFLINE_TEST(canonical_acknowledgment_has_no_implicit_cross_object_effect),
 OFFLINE_TEST(bound_projection_uses_owner_drained_terminal_after_retry),
 OFFLINE_TEST(binding_refuses_identity_mismatches_and_legacy_bypasses),
 OFFLINE_TEST(legacy_drained_owner_result_and_capacity_are_supported)};
 return offline_test::run_all(cases,sizeof cases/sizeof cases[0],"terminal_lease_integration");
}
