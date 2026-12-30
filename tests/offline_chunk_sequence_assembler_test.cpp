// test_chunk_sequence_assembler.cpp: regression fixtures for (2) ChunkSequenceAssembler.
// Synthetic binary records only.
#include <cstdint>
#include <cstring>

#include "mmrl_offline/chunk_sequence_assembler.hpp"
#include "offline_test_harness.hpp"

using namespace mmrl_offline;

namespace {

ChunkAssemblerLimits small_limits() {
  ChunkAssemblerLimits l;
  l.max_chunks = 4;
  l.max_chunk_bytes = 4;
  l.max_record_bytes = 12;
  return l;
}

const std::uint8_t kA[3] = {0xA0, 0xA1, 0xA2};
const std::uint8_t kB[2] = {0xB0, 0xB1};
const std::uint8_t kC[4] = {0xC0, 0xC1, 0xC2, 0xC3};

void invalid_limits_refuse_everything() {
  ChunkAssemblerLimits l = small_limits();
  l.max_record_bytes = 2;  // below max_chunk_bytes
  ChunkSequenceAssembler a(l);
  CHECK(a.status() == AssemblerStatus::InvalidConfig);
  CHECK(a.begin_record(1, 1) == AssemblerStatus::InvalidConfig);
  ChunkAssemblerLimits z = small_limits();
  z.max_chunks = kMaxChunksPerRecord + 1;
  ChunkSequenceAssembler b(z);
  CHECK(b.status() == AssemblerStatus::InvalidConfig);
}

void in_order_record_assembles_exactly() {
  ChunkSequenceAssembler a(small_limits());
  ChunkOutcome o = ChunkOutcome::None;
  CHECK(a.begin_record(7, 3) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(7, 0, kA, 3, &o) == AssemblerStatus::Ok && o == ChunkOutcome::Accepted);
  CHECK(a.add_chunk(7, 1, kB, 2, &o) == AssemblerStatus::Ok && o == ChunkOutcome::Accepted);
  CHECK(a.add_chunk(7, 2, kC, 4, &o) == AssemblerStatus::Ok && o == ChunkOutcome::AcceptedCompletes);
  std::uint8_t out[16] = {};
  std::size_t need = 0;
  CHECK(a.assemble(7, out, sizeof out, &need) == AssemblerStatus::Ok);
  CHECK(need == 9);
  const std::uint8_t want[9] = {0xA0, 0xA1, 0xA2, 0xB0, 0xB1, 0xC0, 0xC1, 0xC2, 0xC3};
  CHECK(std::memcmp(out, want, 9) == 0);
  CHECK(!a.record_open());
  CHECK(a.stats().records_assembled == 1);
  CHECK(a.stats().reordered == 0);
}

void reordered_chunks_assemble_in_index_order() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(8, 3) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(8, 2, kC, 4, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(8, 0, kA, 3, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(8, 1, kB, 2, nullptr) == AssemblerStatus::Ok);
  CHECK(a.stats().reordered == 2);
  std::uint8_t out[9] = {};
  std::size_t need = 0;
  CHECK(a.assemble(8, out, sizeof out, &need) == AssemblerStatus::Ok);
  CHECK(out[0] == 0xA0 && out[3] == 0xB0 && out[5] == 0xC0);
}

void identical_duplicate_is_ignored_and_counted() {
  ChunkSequenceAssembler a(small_limits());
  ChunkOutcome o = ChunkOutcome::None;
  CHECK(a.begin_record(9, 2) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(9, 0, kA, 3, &o) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(9, 0, kA, 3, &o) == AssemblerStatus::Ok && o == ChunkOutcome::DuplicateIgnored);
  CHECK(a.received() == 1);
  CHECK(a.bytes_held() == 3);
  CHECK(a.stats().duplicates == 1);
}

void conflicting_duplicate_is_refused_without_change() {
  ChunkSequenceAssembler a(small_limits());
  ChunkOutcome o = ChunkOutcome::Accepted;
  CHECK(a.begin_record(10, 2) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(10, 1, kA, 3, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(10, 1, kB, 2, &o) == AssemblerStatus::Conflict);
  CHECK(o == ChunkOutcome::None);
  CHECK(a.received() == 1 && a.bytes_held() == 3);
  CHECK(a.stats().conflicts == 1);
}

void missing_chunks_listed_and_assemble_refused() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(11, 4) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(11, 1, kB, 2, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(11, 3, kB, 2, nullptr) == AssemblerStatus::Ok);
  std::uint32_t miss[1] = {};
  std::uint32_t n = 0;
  CHECK(a.missing(miss, 1, &n) == AssemblerStatus::Ok);
  CHECK(n == 2 && miss[0] == 0);  // full count reported even though cap is 1
  std::uint8_t out[16];
  std::size_t need = 0;
  CHECK(a.assemble(11, out, sizeof out, &need) == AssemblerStatus::Incomplete);
  CHECK(a.record_open());
}

void out_of_range_and_wrong_record_refused() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.add_chunk(1, 0, kA, 3, nullptr) == AssemblerStatus::NoRecord);
  CHECK(a.begin_record(12, 2) == AssemblerStatus::Ok);
  CHECK(a.begin_record(13, 2) == AssemblerStatus::RecordInProgress);
  CHECK(a.add_chunk(12, 2, kA, 3, nullptr) == AssemblerStatus::IndexOutOfRange);
  CHECK(a.add_chunk(99, 0, kA, 3, nullptr) == AssemblerStatus::WrongRecord);
  CHECK(a.begin_record(14, 0) == AssemblerStatus::RecordInProgress);
  CHECK(a.received() == 0);
}

void size_limits_refuse_before_commit() {
  ChunkSequenceAssembler a(small_limits());
  const std::uint8_t five[5] = {1, 2, 3, 4, 5};
  CHECK(a.begin_record(15, 4) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(15, 0, five, 5, nullptr) == AssemblerStatus::ChunkTooLarge);
  CHECK(a.add_chunk(15, 0, kC, 4, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(15, 1, kC, 4, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(15, 2, kC, 4, nullptr) == AssemblerStatus::Ok);  // 12 bytes: at the cap
  CHECK(a.add_chunk(15, 3, kA, 1, nullptr) == AssemblerStatus::RecordTooLarge);
  CHECK(a.bytes_held() == 12 && a.received() == 3);
  ChunkSequenceAssembler b(small_limits());
  CHECK(b.begin_record(16, 5) == AssemblerStatus::TooManyChunks);
  CHECK(!b.record_open());
}

void buffer_too_small_reports_size_and_keeps_record() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(17, 1) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(17, 0, kC, 4, nullptr) == AssemblerStatus::Ok);
  std::uint8_t out[3];
  std::size_t need = 0;
  CHECK(a.assemble(17, out, sizeof out, &need) == AssemblerStatus::BufferTooSmall);
  CHECK(need == 4);
  CHECK(a.record_open() && a.complete());
}

void repeat_assemble_after_completion_is_refused() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(18, 1) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(18, 0, kB, 2, nullptr) == AssemblerStatus::Ok);
  std::uint8_t out[4];
  std::size_t need = 0;
  CHECK(a.assemble(18, out, sizeof out, &need) == AssemblerStatus::Ok);
  CHECK(a.assemble(18, out, sizeof out, &need) == AssemblerStatus::NoRecord);
  CHECK(a.stats().records_assembled == 1);
}

void abandon_frees_space_and_is_idempotent() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(19, 3) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(19, 0, kC, 4, nullptr) == AssemblerStatus::Ok);
  CHECK(a.abandon() == AssemblerStatus::Ok);
  CHECK(a.abandon() == AssemblerStatus::Ok);
  CHECK(a.stats().records_abandoned == 1);
  CHECK(!a.record_open() && a.bytes_held() == 0);
  CHECK(a.begin_record(20, 3) == AssemblerStatus::Ok);  // slots were cleared
  CHECK(a.received() == 0);
}

void zero_length_chunks_are_valid() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(21, 2) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(21, 0, nullptr, 0, nullptr) == AssemblerStatus::Ok);
  CHECK(a.add_chunk(21, 1, nullptr, 0, nullptr) == AssemblerStatus::Ok);
  std::size_t need = 99;
  CHECK(a.assemble(21, nullptr, 0, &need) == AssemblerStatus::Ok);
  CHECK(need == 0);
}


void record_limit_is_checked_before_arena_allocation() {
  ChunkAssemblerLimits limits=small_limits();
  limits.max_record_bytes=kMaxAssemblerRecordBytes+1;
  ChunkSequenceAssembler rejected(limits);
  CHECK(rejected.status()==AssemblerStatus::InvalidConfig);
  CHECK(rejected.begin_record(1,1)==AssemblerStatus::InvalidConfig);
  limits.max_record_bytes=static_cast<std::size_t>(-1);
  ChunkSequenceAssembler huge(limits);
  CHECK(huge.status()==AssemblerStatus::InvalidConfig);
  limits.max_record_bytes=kMaxAssemblerRecordBytes;
  ChunkSequenceAssembler exact(limits);
  CHECK(exact.status()==AssemblerStatus::Ok || exact.status()==AssemblerStatus::AllocationFailed);
}

void completed_and_abandoned_ids_are_not_reusable() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(0,1)==AssemblerStatus::InvalidArgument);
  CHECK(a.begin_record(8,1)==AssemblerStatus::Ok);
  CHECK(a.add_chunk(8,0,kA,3,nullptr)==AssemblerStatus::Ok);
  std::uint8_t out[3]={};std::size_t n=99;
  CHECK(a.assemble(8,out,3,&n)==AssemblerStatus::Ok && n==3);
  CHECK(a.begin_record(8,1)==AssemblerStatus::StaleRecord);
  CHECK(a.begin_record(7,1)==AssemblerStatus::StaleRecord);
  CHECK(!a.record_open());
  CHECK(a.begin_record(9,1)==AssemblerStatus::Ok);
  CHECK(a.add_chunk(8,0,kC,4,nullptr)==AssemblerStatus::WrongRecord);
  CHECK(a.received()==0);
  CHECK(a.abandon()==AssemblerStatus::Ok);
  CHECK(a.begin_record(9,1)==AssemblerStatus::StaleRecord);
  CHECK(a.begin_record(10,1)==AssemblerStatus::Ok);
  CHECK(a.add_chunk(10,0,kB,2,nullptr)==AssemblerStatus::Ok);
  CHECK(a.assemble(10,out,3,&n)==AssemblerStatus::Ok && n==2);
  CHECK(out[0]==kB[0] && out[1]==kB[1]);
}

void rejected_begin_preserves_id_sequence_and_maximum_exhausts() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(10,0)==AssemblerStatus::InvalidArgument);
  CHECK(a.begin_record(10,5)==AssemblerStatus::TooManyChunks);
  CHECK(a.begin_record(10,1)==AssemblerStatus::Ok);
  CHECK(a.begin_record(20,1)==AssemblerStatus::RecordInProgress);
  CHECK(a.abandon()==AssemblerStatus::Ok);
  CHECK(a.begin_record(20,1)==AssemblerStatus::Ok);
  CHECK(a.abandon()==AssemblerStatus::Ok);
  CHECK(a.begin_record(~std::uint64_t{0},1)==AssemblerStatus::Ok);
  CHECK(a.abandon()==AssemblerStatus::Ok);
  CHECK(a.begin_record(~std::uint64_t{0},1)==AssemblerStatus::StaleRecord);
  CHECK(a.begin_record(1,1)==AssemblerStatus::StaleRecord);
  CHECK(!a.record_open() && a.bytes_held()==0);
}

void refused_outputs_are_precisely_documented() {
  ChunkSequenceAssembler a(small_limits());
  CHECK(a.begin_record(1,1)==AssemblerStatus::Ok);
  std::uint8_t out[4]={1,2,3,4};std::size_t n=99;
  CHECK(a.assemble(1,out,sizeof out,&n)==AssemblerStatus::Incomplete && n==99);
  ChunkOutcome outcome=ChunkOutcome::Accepted;
  CHECK(a.add_chunk(2,0,kA,3,&outcome)==AssemblerStatus::WrongRecord && outcome==ChunkOutcome::None);
  CHECK(a.add_chunk(1,0,kA,3,&outcome)==AssemblerStatus::Ok);
  CHECK(a.assemble(1,out,2,&n)==AssemblerStatus::BufferTooSmall && n==3);
  CHECK(out[0]==1 && out[1]==2 && out[2]==3 && out[3]==4);
  CHECK(a.assemble(1,out,4,&n)==AssemblerStatus::Ok && n==3);
  std::uint32_t miss=99,count=99;
  CHECK(a.missing(&miss,1,&count)==AssemblerStatus::NoRecord && miss==99 && count==99);
  CHECK(a.stats().refused==3);
}

const offline_test::TestCase kCases[] = {
    OFFLINE_TEST(invalid_limits_refuse_everything),
    OFFLINE_TEST(in_order_record_assembles_exactly),
    OFFLINE_TEST(reordered_chunks_assemble_in_index_order),
    OFFLINE_TEST(identical_duplicate_is_ignored_and_counted),
    OFFLINE_TEST(conflicting_duplicate_is_refused_without_change),
    OFFLINE_TEST(missing_chunks_listed_and_assemble_refused),
    OFFLINE_TEST(out_of_range_and_wrong_record_refused),
    OFFLINE_TEST(size_limits_refuse_before_commit),
    OFFLINE_TEST(buffer_too_small_reports_size_and_keeps_record),
    OFFLINE_TEST(repeat_assemble_after_completion_is_refused),
    OFFLINE_TEST(abandon_frees_space_and_is_idempotent),
    OFFLINE_TEST(zero_length_chunks_are_valid),
    OFFLINE_TEST(record_limit_is_checked_before_arena_allocation),
    OFFLINE_TEST(completed_and_abandoned_ids_are_not_reusable),
    OFFLINE_TEST(rejected_begin_preserves_id_sequence_and_maximum_exhausts),
    OFFLINE_TEST(refused_outputs_are_precisely_documented),
};

}  // namespace

int main() { return offline_test::run_all(kCases, sizeof kCases / sizeof kCases[0], "chunk_sequence_assembler"); }
