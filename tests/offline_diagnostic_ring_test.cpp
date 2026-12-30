// test_diagnostic_ring.cpp: regression fixtures for (7) DiagnosticRing.
// Synthetic diagnostic text only; no actual external data.
#include <cstdint>
#include <cstring>
#include <array>

#include "mmrl_offline/diagnostic_ring.hpp"
#include "offline_test_harness.hpp"

using namespace mmrl_offline;

namespace {

DiagRingConfig cfg(std::size_t records, std::size_t text, std::uint64_t first = 1) {
  DiagRingConfig c;
  c.record_capacity = records;
  c.text_limit = text;
  c.first_sequence = first;
  return c;
}

DiagStatus push_text(DiagnosticRing& r, const char* s, std::uint64_t* seq = nullptr) {
  return r.push(DiagSeverity::Info, 1, 0, s, std::strlen(s), seq);
}

void invalid_config_refuses_push() {
  DiagnosticRing a(cfg(0, 8));
  DiagnosticRing b(cfg(4, kMaxDiagText + 1));
  DiagnosticRing c(cfg(4, 8, 0));
  CHECK(a.status() == DiagStatus::InvalidConfig);
  CHECK(b.status() == DiagStatus::InvalidConfig);
  CHECK(push_text(c, "x") == DiagStatus::InvalidConfig);
}

void sequences_are_consecutive_from_first() {
  DiagnosticRing r(cfg(4, 16, 100));
  std::uint64_t s1 = 0, s2 = 0;
  CHECK(push_text(r, "alpha", &s1) == DiagStatus::Ok);
  CHECK(push_text(r, "beta", &s2) == DiagStatus::Ok);
  CHECK(s1 == 100 && s2 == 101);
  CHECK(r.oldest_sequence() == 100 && r.next_sequence() == 102);
}

void full_ring_overwrites_oldest_and_counts() {
  DiagnosticRing r(cfg(3, 8));
  for (int i = 0; i < 5; ++i) CHECK(push_text(r, "rec") == DiagStatus::Ok);
  CHECK(r.size() == 3);
  CHECK(r.counters().overwritten == 2);
  CHECK(r.oldest_sequence() == 3);
  DiagRecord out[3];
  std::size_t n = 0;
  std::uint64_t lost = 0;
  CHECK(r.copy_since(1, out, 3, &n, &lost) == DiagStatus::Ok);
  CHECK(n == 3 && out[0].sequence == 3 && out[2].sequence == 5);
  CHECK(lost == 2);
}

void long_text_is_cut_and_flagged() {
  DiagnosticRing r(cfg(2, 4));
  CHECK(push_text(r, "abcdefgh") == DiagStatus::Ok);
  DiagRecord out[1];
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 1, &n, nullptr) == DiagStatus::Ok && n == 1);
  CHECK(out[0].text_len == 4 && out[0].truncated);
  CHECK(std::strcmp(out[0].text, "abcd") == 0);
  CHECK(r.counters().truncated == 1);
}

void text_at_exact_limit_is_not_truncated() {
  DiagnosticRing r(cfg(2, 4));
  CHECK(push_text(r, "wxyz") == DiagStatus::Ok);
  DiagRecord out[1];
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 1, &n, nullptr) == DiagStatus::Ok);
  CHECK(!out[0].truncated && out[0].text_len == 4);
}

void non_printable_bytes_are_sanitized() {
  DiagnosticRing r(cfg(2, 16));
  const char raw[5] = {'o', '\n', 'k', '\x01', '\0'};
  CHECK(r.push(DiagSeverity::Warning, 2, 7, raw, 5, nullptr) == DiagStatus::Ok);
  DiagRecord out[1];
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 1, &n, nullptr) == DiagStatus::Ok);
  CHECK(std::strcmp(out[0].text, "o?k??") == 0);
  CHECK(r.counters().sanitized_bytes == 3);
  CHECK(out[0].code == 7 && out[0].severity == DiagSeverity::Warning);
}

void null_text_with_length_is_refused_without_change() {
  DiagnosticRing r(cfg(2, 8));
  CHECK(r.push(DiagSeverity::Error, 1, 1, nullptr, 3, nullptr) == DiagStatus::InvalidArgument);
  CHECK(r.size() == 0 && r.next_sequence() == 1);
  CHECK(r.push(DiagSeverity::Error, 1, 1, nullptr, 0, nullptr) == DiagStatus::Ok);
}

void sequence_exhaustion_refuses_instead_of_wrapping() {
  DiagnosticRing r(cfg(2, 8, ~std::uint64_t{0} - 1));
  std::uint64_t s = 0;
  CHECK(push_text(r, "last", &s) == DiagStatus::Ok && s == ~std::uint64_t{0} - 1);
  CHECK(push_text(r, "more") == DiagStatus::SequenceExhausted);
  CHECK(r.size() == 1);
  CHECK(r.counters().refused == 1);
}

void copy_since_filters_and_respects_cap() {
  DiagnosticRing r(cfg(8, 8));
  for (int i = 0; i < 6; ++i) CHECK(push_text(r, "x") == DiagStatus::Ok);
  DiagRecord out[2];
  std::size_t n = 0;
  std::uint64_t lost = 99;
  CHECK(r.copy_since(4, out, 2, &n, &lost) == DiagStatus::Ok);
  CHECK(n == 2 && out[0].sequence == 4 && out[1].sequence == 5);
  CHECK(lost == 0);
  CHECK(r.copy_since(1, nullptr, 1, &n, nullptr) == DiagStatus::InvalidArgument);
  CHECK(r.size() == 6);  // reading removes nothing
}

void clear_keeps_sequence_monotonic() {
  DiagnosticRing r(cfg(4, 8));
  CHECK(push_text(r, "a") == DiagStatus::Ok);
  CHECK(push_text(r, "b") == DiagStatus::Ok);
  r.clear();
  std::uint64_t s = 0;
  CHECK(push_text(r, "c", &s) == DiagStatus::Ok && s == 3);
  DiagRecord out[4];
  std::size_t n = 0;
  std::uint64_t lost = 0;
  CHECK(r.copy_since(1, out, 4, &n, &lost) == DiagStatus::Ok && n == 1 && lost == 2);
}

// ---- R6 cases: byte initialization, sanitation is not redaction, severity ----

bool all_zero(const void* p, std::size_t n) {
  const unsigned char* b = static_cast<const unsigned char*>(p);
  for (std::size_t i = 0; i < n; ++i)
    if (b[i] != 0) return false;
  return true;
}

bool tail_is_zero(const DiagRecord& r) {
  return all_zero(r.text + r.text_len, sizeof r.text - r.text_len) && all_zero(r.reserved, sizeof r.reserved);
}

void fresh_ring_slots_are_all_zero() {
  DiagnosticRing r(cfg(3, 16));
  for (std::size_t i = 0; i < 3; ++i) {
    DiagRecord raw;
    std::memset(static_cast<void*>(&raw), 0xAB, sizeof raw);
    CHECK(r.copy_raw_slot(i, &raw) == DiagStatus::Ok);
    CHECK(all_zero(&raw, sizeof raw));
  }
}

void overwrite_with_shorter_text_leaves_zero_tail() {
  DiagnosticRing r(cfg(1, 32));
  CHECK(push_text(r, "synthetic-long-text-0123456789") == DiagStatus::Ok);
  CHECK(push_text(r, "ok") == DiagStatus::Ok);  // overwrites the only slot
  CHECK(r.counters().overwritten == 1);
  DiagRecord out[1];
  std::memset(static_cast<void*>(out), 0xAB, sizeof out);
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 1, &n, nullptr) == DiagStatus::Ok && n == 1);
  CHECK(out[0].text_len == 2 && std::strcmp(out[0].text, "ok") == 0);
  CHECK(tail_is_zero(out[0]));
  DiagRecord raw;
  CHECK(r.copy_raw_slot(0, &raw) == DiagStatus::Ok);
  CHECK(tail_is_zero(raw));
  CHECK(std::memcmp(&raw, &out[0], sizeof raw) == 0);  // copy is the exact stored bytes
}

void wrapped_ring_records_all_have_zero_tails() {
  DiagnosticRing r(cfg(3, 24));
  const char* texts[] = {"aaaaaaaaaaaaaaaaaaaa", "bbbbbbbbbbbbbbbb", "cccccccccccc", "d", "ee", "fff"};
  for (const char* t : texts) CHECK(push_text(r, t) == DiagStatus::Ok);
  DiagRecord out[3];
  std::memset(static_cast<void*>(out), 0xAB, sizeof out);
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 3, &n, nullptr) == DiagStatus::Ok && n == 3);
  CHECK(std::strcmp(out[0].text, "d") == 0 && std::strcmp(out[2].text, "fff") == 0);
  for (std::size_t i = 0; i < n; ++i) CHECK(tail_is_zero(out[i]));
}

void truncated_overwrite_keeps_tail_zero() {
  DiagnosticRing r(cfg(1, 4));
  CHECK(push_text(r, "wxyz") == DiagStatus::Ok);
  CHECK(push_text(r, "abcdefgh") == DiagStatus::Ok);  // cut to "abcd"
  DiagRecord raw;
  CHECK(r.copy_raw_slot(0, &raw) == DiagStatus::Ok);
  CHECK(raw.truncated && raw.text_len == 4 && std::strcmp(raw.text, "abcd") == 0);
  CHECK(tail_is_zero(raw));
}

void clear_zeroes_every_slot() {
  DiagnosticRing r(cfg(4, 16));
  for (int i = 0; i < 6; ++i) CHECK(push_text(r, "synthetic-payload") == DiagStatus::Ok);
  r.clear();
  CHECK(r.size() == 0 && r.counters().size == 0 && r.oldest_sequence() == 0);
  for (std::size_t i = 0; i < r.capacity(); ++i) {
    DiagRecord raw;
    std::memset(static_cast<void*>(&raw), 0xAB, sizeof raw);
    CHECK(r.copy_raw_slot(i, &raw) == DiagStatus::Ok);
    CHECK(all_zero(&raw, sizeof raw));
  }
  std::uint64_t s = 0;
  CHECK(push_text(r, "next", &s) == DiagStatus::Ok && s == 7);  // still monotonic
}

void clear_on_failed_ring_is_safe() {
  DiagnosticRing r(cfg(0, 8));
  r.clear();
  DiagRecord raw;
  CHECK(r.copy_raw_slot(0, &raw) == DiagStatus::InvalidConfig);
  CHECK(r.capacity() == 0);
}

void copy_raw_slot_checks_arguments() {
  DiagnosticRing r(cfg(2, 8));
  DiagRecord raw;
  CHECK(r.copy_raw_slot(2, &raw) == DiagStatus::InvalidArgument);
  CHECK(r.copy_raw_slot(0, nullptr) == DiagStatus::InvalidArgument);
}

void sanitation_is_not_redaction() {
  // Synthetic secret-shaped text. Every byte is printable, so all of it is kept.
  DiagnosticRing r(cfg(2, 64));
  const char* s = "token=SYNTHETIC-not-a-secret user=example@example.invalid";
  CHECK(push_text(r, s) == DiagStatus::Ok);
  DiagRecord out[1];
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 1, &n, nullptr) == DiagStatus::Ok && n == 1);
  CHECK(std::strcmp(out[0].text, s) == 0);
  CHECK(r.counters().sanitized_bytes == 0);
}

void sanitation_only_touches_non_printable_bytes() {
  DiagnosticRing r(cfg(2, 32));
  const char raw[] = {'k', 'e', 'y', '=', '\t', 'v', '\x7f', '1'};
  CHECK(r.push(DiagSeverity::Info, 1, 0, raw, sizeof raw, nullptr) == DiagStatus::Ok);
  DiagRecord out[1];
  std::size_t n = 0;
  CHECK(r.copy_since(0, out, 1, &n, nullptr) == DiagStatus::Ok);
  CHECK(std::strcmp(out[0].text, "key=?v?1") == 0);  // the value is still readable
  CHECK(r.counters().sanitized_bytes == 2);
}

void invalid_severity_is_refused_without_change() {
  DiagnosticRing r(cfg(2, 8));
  const DiagSeverity bad = static_cast<DiagSeverity>(9);
  CHECK(!diag_severity_valid(bad));
  CHECK(r.push(bad, 1, 0, "x", 1, nullptr) == DiagStatus::InvalidArgument);
  CHECK(r.size() == 0 && r.next_sequence() == 1);
  CHECK(r.counters().refused == 1 && r.counters().pushed == 0);
  CHECK(diag_severity_valid(DiagSeverity::Error) && diag_severity_valid(DiagSeverity::Debug));
}

void exact_record_and_text_capacity_boundaries() {
  DiagnosticRing too_many(cfg(kMaxDiagRecords + 1, kMaxDiagText));
  CHECK(too_many.status() == DiagStatus::InvalidConfig && too_many.capacity() == 0);
  DiagnosticRing zero_text(cfg(1, 0));
  CHECK(zero_text.status() == DiagStatus::InvalidConfig);
  DiagnosticRing r(cfg(kMaxDiagRecords, kMaxDiagText, 100));
  CHECK(r.status() == DiagStatus::Ok && r.capacity() == kMaxDiagRecords);
  std::array<char, kMaxDiagText> input{};
  input.fill('x');  // deliberately no NUL terminator
  for (std::size_t i = 0; i < kMaxDiagRecords; ++i)
    CHECK(r.push(DiagSeverity::Info, 1, 0, input.data(), input.size(), nullptr) == DiagStatus::Ok);
  CHECK(r.size() == kMaxDiagRecords && r.counters().overwritten == 0);
  CHECK(r.oldest_sequence() == 100 && r.next_sequence() == 100 + kMaxDiagRecords);
  DiagRecord one;
  std::size_t count = 77;
  std::uint64_t lost = 99;
  CHECK(r.copy_since(100, &one, 1, &count, &lost) == DiagStatus::Ok && count == 1 && lost == 0);
  CHECK(one.text_len == kMaxDiagText && !one.truncated && one.text[kMaxDiagText] == '\0');
  CHECK(push_text(r, "z") == DiagStatus::Ok && r.counters().overwritten == 1);
  CHECK(r.copy_since(100, nullptr, 0, &count, &lost) == DiagStatus::Ok && count == 0 && lost == 1);
  CHECK(r.copy_since(100 + kMaxDiagRecords + 1, &one, 1, &count, &lost) == DiagStatus::Ok && count == 0 && lost == 0);
  r.clear();
  CHECK(r.copy_raw_slot(0, &one) == DiagStatus::Ok && all_zero(&one, sizeof one));
  CHECK(r.copy_raw_slot(kMaxDiagRecords - 1, &one) == DiagStatus::Ok && all_zero(&one, sizeof one));
}

void exhausted_clear_and_output_transaction() {
  const std::uint64_t maximum = ~std::uint64_t{0};
  DiagnosticRing r(cfg(2, 8, maximum - 2));
  CHECK(push_text(r, "a") == DiagStatus::Ok && push_text(r, "b") == DiagStatus::Ok);
  CHECK(r.next_sequence() == maximum && r.size() == 2);
  std::uint64_t seq = 47;
  CHECK(push_text(r, "no", &seq) == DiagStatus::SequenceExhausted && seq == 47);
  CHECK(r.next_sequence() == maximum && r.size() == 2 && r.counters().pushed == 2);
  r.clear();
  CHECK(r.size() == 0 && r.next_sequence() == maximum);
  std::size_t count = 11;
  std::uint64_t lost = 12;
  CHECK(r.copy_since(0, nullptr, 0, &count, &lost) == DiagStatus::Ok && count == 0 && lost == 2);
  count = 11; lost = 12;
  CHECK(r.copy_since(0, nullptr, 1, &count, &lost) == DiagStatus::InvalidArgument && count == 11 && lost == 12);
  CHECK(r.copy_since(0, nullptr, 0, nullptr, &lost) == DiagStatus::InvalidArgument && lost == 12);
  CHECK(push_text(r, "still no", &seq) == DiagStatus::SequenceExhausted && seq == 47);
  CHECK(r.counters().refused == 2 && r.counters().overwritten == 0);
}

const offline_test::TestCase kCases[] = {
    OFFLINE_TEST(invalid_config_refuses_push),
    OFFLINE_TEST(sequences_are_consecutive_from_first),
    OFFLINE_TEST(full_ring_overwrites_oldest_and_counts),
    OFFLINE_TEST(long_text_is_cut_and_flagged),
    OFFLINE_TEST(text_at_exact_limit_is_not_truncated),
    OFFLINE_TEST(non_printable_bytes_are_sanitized),
    OFFLINE_TEST(null_text_with_length_is_refused_without_change),
    OFFLINE_TEST(sequence_exhaustion_refuses_instead_of_wrapping),
    OFFLINE_TEST(copy_since_filters_and_respects_cap),
    OFFLINE_TEST(clear_keeps_sequence_monotonic),
    OFFLINE_TEST(fresh_ring_slots_are_all_zero),
    OFFLINE_TEST(overwrite_with_shorter_text_leaves_zero_tail),
    OFFLINE_TEST(wrapped_ring_records_all_have_zero_tails),
    OFFLINE_TEST(truncated_overwrite_keeps_tail_zero),
    OFFLINE_TEST(clear_zeroes_every_slot),
    OFFLINE_TEST(clear_on_failed_ring_is_safe),
    OFFLINE_TEST(copy_raw_slot_checks_arguments),
    OFFLINE_TEST(sanitation_is_not_redaction),
    OFFLINE_TEST(sanitation_only_touches_non_printable_bytes),
    OFFLINE_TEST(invalid_severity_is_refused_without_change),
    OFFLINE_TEST(exact_record_and_text_capacity_boundaries),
    OFFLINE_TEST(exhausted_clear_and_output_transaction),
};

}  // namespace

int main() { return offline_test::run_all(kCases, sizeof kCases / sizeof kCases[0], "diagnostic_ring"); }
