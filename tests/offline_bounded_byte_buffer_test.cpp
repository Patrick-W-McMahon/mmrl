// test_bounded_byte_buffer.cpp: regression fixtures for (1) BoundedByteBuffer.
// R6 revision of the R4 file (preimage SHA-256 6926d633... in OFFLINE_CORE_MANIFEST.md):
// the twelve R4 cases are kept unchanged and R6 cases are added after them.
// Synthetic bytes only; direct C++17 regression fixtures.
#include <cstdint>
#include <cstring>
#include <utility>

#include "mmrl_offline/bounded_byte_buffer.hpp"
#include "offline_test_harness.hpp"

using namespace mmrl_offline;

namespace {

const std::uint8_t kPattern[8] = {0x10, 0x21, 0x32, 0x43, 0x54, 0x65, 0x76, 0x87};

void zero_capacity_is_invalid_and_refuses_everything() {
  BoundedByteBuffer b(0);
  CHECK(b.status() == BufferStatus::InvalidArgument);
  CHECK(b.append(kPattern, 1) == BufferStatus::InvalidArgument);
  CHECK(b.size() == 0);
}

void append_to_exact_capacity_then_refuse_one_more() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 8) == BufferStatus::Ok);
  CHECK(b.remaining() == 0);
  CHECK(b.append(kPattern, 1) == BufferStatus::CapacityExceeded);
  CHECK(b.equals(kPattern, 8));
  CHECK(b.mutation_count() == 1);
  CHECK(b.refused_count() == 1);
}

void failed_append_leaves_contents_unchanged() {
  BoundedByteBuffer b(6);
  CHECK(b.append(kPattern, 4) == BufferStatus::Ok);
  CHECK(b.append(kPattern + 4, 3) == BufferStatus::CapacityExceeded);  // 4 + 3 > 6
  CHECK(b.size() == 4);
  CHECK(b.equals(kPattern, 4));
}

void null_source_with_length_is_invalid() {
  BoundedByteBuffer b(4);
  CHECK(b.append(nullptr, 1) == BufferStatus::InvalidArgument);
  CHECK(b.append(nullptr, 0) == BufferStatus::Ok);
  CHECK(b.size() == 0);
  CHECK(b.mutation_count() == 0);  // a zero-length append is not a mutation
}

void insert_in_middle_shifts_tail() {
  BoundedByteBuffer b(8);
  const std::uint8_t head[3] = {1, 2, 5};
  const std::uint8_t mid[2] = {3, 4};
  const std::uint8_t want[5] = {1, 2, 3, 4, 5};
  CHECK(b.append(head, 3) == BufferStatus::Ok);
  CHECK(b.insert(2, mid, 2) == BufferStatus::Ok);
  CHECK(b.equals(want, 5));
  CHECK(b.insert(6, mid, 1) == BufferStatus::OutOfRange);
  CHECK(b.equals(want, 5));
}

void erase_range_and_reject_out_of_range() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 8) == BufferStatus::Ok);
  CHECK(b.erase(2, 3) == BufferStatus::Ok);
  const std::uint8_t want[5] = {0x10, 0x21, 0x65, 0x76, 0x87};
  CHECK(b.equals(want, 5));
  CHECK(b.erase(4, 2) == BufferStatus::OutOfRange);  // only one byte from position 4
  CHECK(b.erase(6, 0) == BufferStatus::OutOfRange);
  CHECK(b.equals(want, 5));
}

void consume_front_copies_and_removes() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 5) == BufferStatus::Ok);
  std::uint8_t out[8] = {};
  CHECK(b.consume_front(out, 6) == BufferStatus::OutOfRange);
  CHECK(b.size() == 5);
  CHECK(b.consume_front(out, 2) == BufferStatus::Ok);
  CHECK(out[0] == 0x10 && out[1] == 0x21);
  CHECK(b.equals(kPattern + 2, 3));
}

void overlapping_source_is_refused() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 4) == BufferStatus::Ok);
  CHECK(b.append(b.data(), 2) == BufferStatus::Overlap);
  CHECK(b.size() == 4);
  std::uint8_t one = 0;
  CHECK(b.byte_at(3, &one) == BufferStatus::Ok && one == 0x43);
  CHECK(b.byte_at(4, &one) == BufferStatus::OutOfRange);
}

void length_sum_overflow_is_refused_without_change() {
  BoundedByteBuffer b(4);
  CHECK(b.append(kPattern, 2) == BufferStatus::Ok);
  CHECK(b.append(kPattern, static_cast<std::size_t>(-1)) == BufferStatus::Overflow);
  CHECK(b.size() == 2);
}

void copy_out_does_not_change_buffer() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 8) == BufferStatus::Ok);
  std::uint8_t out[3] = {};
  const std::uint64_t before = b.mutation_count();
  CHECK(b.copy_out(5, out, 3) == BufferStatus::Ok);
  CHECK(out[0] == 0x65 && out[2] == 0x87);
  CHECK(b.copy_out(6, out, 3) == BufferStatus::OutOfRange);
  CHECK(b.mutation_count() == before);
}

void moved_from_buffer_refuses_and_target_keeps_bytes() {
  BoundedByteBuffer a(8);
  CHECK(a.append(kPattern, 3) == BufferStatus::Ok);
  BoundedByteBuffer b(std::move(a));
  CHECK(b.equals(kPattern, 3));
  CHECK(a.size() == 0);
  CHECK(a.append(kPattern, 1) != BufferStatus::Ok);
}

void clear_then_reuse_full_capacity() {
  BoundedByteBuffer b(4);
  CHECK(b.append(kPattern, 4) == BufferStatus::Ok);
  b.clear();
  CHECK(b.size() == 0);
  CHECK(b.append(kPattern + 4, 4) == BufferStatus::Ok);
  CHECK(b.equals(kPattern + 4, 4));
}

// ---- R6 cases: byte_at alias, hard ceiling, statistics contract, zeroed storage ----

// The workload config accepts buffer.bytes up to 16 MiB (workload_config.cpp);
// the ceiling must not reject a configuration that the parser accepts.
static_assert(kMaxBoundedBufferCapacity >= std::size_t{16777216}, "ceiling below config maximum");

bool unused_storage_is_zero(const BoundedByteBuffer& b) {
  for (std::size_t i = b.size(); i < b.capacity(); ++i)
    if (b.data()[i] != 0) return false;
  return true;
}

void byte_at_into_own_storage_is_refused() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 4) == BufferStatus::Ok);
  // Deliberate alias: the buffer's storage is not const, only the view is.
  std::uint8_t* inside_used = const_cast<std::uint8_t*>(b.data()) + 1;
  std::uint8_t* inside_spare = const_cast<std::uint8_t*>(b.data()) + 7;  // past size, inside capacity
  const std::uint64_t refused_before = b.refused_count();
  CHECK(b.byte_at(3, inside_used) == BufferStatus::Overlap);
  CHECK(b.byte_at(0, inside_spare) == BufferStatus::Overlap);
  CHECK(b.equals(kPattern, 4));  // nothing was written
  CHECK(unused_storage_is_zero(b));
  CHECK(b.refused_count() == refused_before + 2);
  CHECK(b.mutation_count() == 1);
  std::uint8_t outside = 0;
  CHECK(b.byte_at(3, &outside) == BufferStatus::Ok && outside == 0x43);
}

void byte_at_checks_range_before_alias() {
  BoundedByteBuffer b(4);
  CHECK(b.append(kPattern, 2) == BufferStatus::Ok);
  std::uint8_t* alias = const_cast<std::uint8_t*>(b.data());
  CHECK(b.byte_at(2, alias) == BufferStatus::OutOfRange);
  CHECK(b.byte_at(0, nullptr) == BufferStatus::InvalidArgument);
}

void copy_out_and_consume_into_own_storage_are_refused() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 6) == BufferStatus::Ok);
  std::uint8_t* spare = const_cast<std::uint8_t*>(b.data()) + 6;
  CHECK(b.copy_out(0, spare, 2) == BufferStatus::Overlap);
  CHECK(b.consume_front(spare, 2) == BufferStatus::Overlap);
  CHECK(b.equals(kPattern, 6));
  CHECK(unused_storage_is_zero(b));
}

void capacity_above_ceiling_is_refused_before_allocation() {
  BoundedByteBuffer b(kMaxBoundedBufferCapacity + 1);
  CHECK(b.status() == BufferStatus::LimitExceeded);
  CHECK(b.capacity() == 0 && b.data() == nullptr);
  CHECK(b.append(kPattern, 1) == BufferStatus::LimitExceeded);
  CHECK(b.refused_count() == 1 && b.mutation_count() == 0);
  BoundedByteBuffer huge(static_cast<std::size_t>(-1));
  CHECK(huge.status() == BufferStatus::LimitExceeded);
  CHECK(BoundedByteBuffer::max_capacity() == kMaxBoundedBufferCapacity);
  CHECK(std::strcmp(buffer_status_name(BufferStatus::LimitExceeded), "LimitExceeded") == 0);
}

void capacity_at_ceiling_is_allowed_or_reports_allocation_failure() {
  // 64 MiB may not be available on a small test machine; either outcome is
  // within the contract, but LimitExceeded is not.
  BoundedByteBuffer b(kMaxBoundedBufferCapacity);
  CHECK(b.status() == BufferStatus::Ok || b.status() == BufferStatus::AllocationFailed);
  if (b.status() == BufferStatus::Ok) CHECK(b.capacity() == kMaxBoundedBufferCapacity);
}

void every_refusal_counts_once_and_changes_nothing_else() {
  BoundedByteBuffer b(4);
  CHECK(b.append(kPattern, 3) == BufferStatus::Ok);
  std::uint8_t out[4] = {};
  std::uint8_t one = 0;
  CHECK(b.append(kPattern, 2) == BufferStatus::CapacityExceeded);      // 1
  CHECK(b.insert(5, kPattern, 1) == BufferStatus::OutOfRange);        // 2
  CHECK(b.erase(1, 3) == BufferStatus::OutOfRange);                   // 3
  CHECK(b.consume_front(out, 4) == BufferStatus::OutOfRange);         // 4
  CHECK(b.copy_out(2, out, 2) == BufferStatus::OutOfRange);           // 5 (const call)
  CHECK(b.byte_at(3, &one) == BufferStatus::OutOfRange);              // 6 (const call)
  CHECK(b.append(nullptr, 1) == BufferStatus::InvalidArgument);       // 7
  CHECK(b.refused_count() == 7);
  CHECK(b.mutation_count() == 1);
  CHECK(b.status() == BufferStatus::Ok && b.size() == 3 && b.equals(kPattern, 3));
}

void ok_no_op_calls_change_neither_counter() {
  BoundedByteBuffer b(4);
  CHECK(b.clear() == BufferStatus::Ok);  // empty: nothing to do
  CHECK(b.append(kPattern, 0) == BufferStatus::Ok);
  CHECK(b.erase(0, 0) == BufferStatus::Ok);
  CHECK(b.consume_front(nullptr, 0) == BufferStatus::Ok);
  CHECK(b.copy_out(0, nullptr, 0) == BufferStatus::Ok);
  CHECK(b.mutation_count() == 0 && b.refused_count() == 0);
  CHECK(b.equals(nullptr, 0));
}

void clear_reports_and_counts_refusal_on_failed_buffer() {
  BoundedByteBuffer b(0);
  CHECK(b.clear() == BufferStatus::InvalidArgument);
  std::uint8_t one = 0;
  CHECK(b.byte_at(0, &one) == BufferStatus::InvalidArgument);
  CHECK(b.refused_count() == 2 && b.mutation_count() == 0);
}

void clear_counts_one_mutation_and_zeroes_storage() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 8) == BufferStatus::Ok);
  CHECK(b.clear() == BufferStatus::Ok);
  CHECK(b.mutation_count() == 2 && b.refused_count() == 0);
  CHECK(b.size() == 0 && unused_storage_is_zero(b));
}

void move_carries_counters_and_moved_from_counts_refusals() {
  BoundedByteBuffer a(8);
  CHECK(a.append(kPattern, 3) == BufferStatus::Ok);
  CHECK(a.append(kPattern, 9) == BufferStatus::CapacityExceeded);
  BoundedByteBuffer b(std::move(a));
  CHECK(b.mutation_count() == 1 && b.refused_count() == 1);
  CHECK(a.status() == BufferStatus::InvalidArgument && a.capacity() == 0 && a.data() == nullptr);
  CHECK(a.clear() == BufferStatus::InvalidArgument);
  CHECK(a.append(kPattern, 1) == BufferStatus::InvalidArgument);
  CHECK(a.refused_count() == 3 && a.mutation_count() == 1);  // kept, then two more refusals
  CHECK(b.refused_count() == 1);                              // the new owner is unaffected
}

void check_order_follows_the_documented_precedence() {
  BoundedByteBuffer b(4);
  CHECK(b.append(kPattern, 2) == BufferStatus::Ok);
  CHECK(b.insert(9, nullptr, 1) == BufferStatus::InvalidArgument);  // null before range
  CHECK(b.insert(9, kPattern, static_cast<std::size_t>(-1)) == BufferStatus::OutOfRange);  // range before overflow
  CHECK(b.append(b.data(), static_cast<std::size_t>(-1)) == BufferStatus::Overflow);  // overflow before overlap
  CHECK(b.append(b.data(), 3) == BufferStatus::CapacityExceeded);  // capacity before overlap
  CHECK(b.append(b.data(), 1) == BufferStatus::Overlap);
  CHECK(b.size() == 2 && b.equals(kPattern, 2));
}

void storage_starts_zero_and_vacated_bytes_are_zeroed() {
  BoundedByteBuffer b(8);
  CHECK(unused_storage_is_zero(b));
  CHECK(b.append(kPattern, 8) == BufferStatus::Ok);
  CHECK(b.erase(1, 2) == BufferStatus::Ok);
  CHECK(b.size() == 6 && unused_storage_is_zero(b));
  std::uint8_t out[3] = {};
  CHECK(b.consume_front(out, 3) == BufferStatus::Ok);
  CHECK(b.size() == 3 && unused_storage_is_zero(b));
  const std::uint8_t want[3] = {0x65, 0x76, 0x87};
  CHECK(b.equals(want, 3));
}


void external_outputs_unchanged_on_refusal_and_zero_length_alias_is_noop() {
  BoundedByteBuffer b(8);
  CHECK(b.append(kPattern, 4) == BufferStatus::Ok);
  std::uint8_t out[4] = {9, 8, 7, 6};
  const std::uint8_t expected[4] = {9, 8, 7, 6};
  CHECK(b.copy_out(3, out, 2) == BufferStatus::OutOfRange);
  CHECK(b.consume_front(out, 5) == BufferStatus::OutOfRange);
  CHECK(b.byte_at(4, out) == BufferStatus::OutOfRange);
  CHECK(std::memcmp(out, expected, sizeof out) == 0);
  CHECK(b.append(b.data(), 0) == BufferStatus::Ok);
  CHECK(b.copy_out(4, const_cast<std::uint8_t*>(b.data()), 0) == BufferStatus::Ok);
  CHECK(b.consume_front(const_cast<std::uint8_t*>(b.data()), 0) == BufferStatus::Ok);
  CHECK(b.mutation_count() == 1 && b.refused_count() == 3);
  CHECK(b.equals(kPattern, 4) && unused_storage_is_zero(b));
}

void separately_owned_buffers_can_exchange_used_bytes() {
  BoundedByteBuffer a(8), b(8);
  CHECK(a.append(kPattern, 4) == BufferStatus::Ok);
  CHECK(b.append(a.data(), a.size()) == BufferStatus::Ok);
  CHECK(b.equals(kPattern, 4) && a.equals(kPattern, 4));
  CHECK(b.erase(0, 4) == BufferStatus::Ok);
  CHECK(unused_storage_is_zero(b) && a.equals(kPattern, 4));
  CHECK(a.mutation_count() == 1 && b.mutation_count() == 2);
}

const offline_test::TestCase kCases[] = {
    OFFLINE_TEST(zero_capacity_is_invalid_and_refuses_everything),
    OFFLINE_TEST(append_to_exact_capacity_then_refuse_one_more),
    OFFLINE_TEST(failed_append_leaves_contents_unchanged),
    OFFLINE_TEST(null_source_with_length_is_invalid),
    OFFLINE_TEST(insert_in_middle_shifts_tail),
    OFFLINE_TEST(erase_range_and_reject_out_of_range),
    OFFLINE_TEST(consume_front_copies_and_removes),
    OFFLINE_TEST(overlapping_source_is_refused),
    OFFLINE_TEST(length_sum_overflow_is_refused_without_change),
    OFFLINE_TEST(copy_out_does_not_change_buffer),
    OFFLINE_TEST(moved_from_buffer_refuses_and_target_keeps_bytes),
    OFFLINE_TEST(clear_then_reuse_full_capacity),
    OFFLINE_TEST(byte_at_into_own_storage_is_refused),
    OFFLINE_TEST(byte_at_checks_range_before_alias),
    OFFLINE_TEST(copy_out_and_consume_into_own_storage_are_refused),
    OFFLINE_TEST(capacity_above_ceiling_is_refused_before_allocation),
    OFFLINE_TEST(capacity_at_ceiling_is_allowed_or_reports_allocation_failure),
    OFFLINE_TEST(every_refusal_counts_once_and_changes_nothing_else),
    OFFLINE_TEST(ok_no_op_calls_change_neither_counter),
    OFFLINE_TEST(clear_reports_and_counts_refusal_on_failed_buffer),
    OFFLINE_TEST(clear_counts_one_mutation_and_zeroes_storage),
    OFFLINE_TEST(move_carries_counters_and_moved_from_counts_refusals),
    OFFLINE_TEST(check_order_follows_the_documented_precedence),
    OFFLINE_TEST(storage_starts_zero_and_vacated_bytes_are_zeroed),
    OFFLINE_TEST(external_outputs_unchanged_on_refusal_and_zero_length_alias_is_noop),
    OFFLINE_TEST(separately_owned_buffers_can_exchange_used_bytes),
};

}  // namespace

int main() { return offline_test::run_all(kCases, sizeof kCases / sizeof kCases[0], "bounded_byte_buffer"); }
