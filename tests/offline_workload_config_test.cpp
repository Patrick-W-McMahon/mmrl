// test_workload_config.cpp: regression fixtures for (9) parse_workload_config.
// Synthetic config text built in the test only; no external or runtime I/O.
#include <cstring>
#include <string>

#include "mmrl_offline/workload_config.hpp"
#include "offline_test_harness.hpp"

using namespace mmrl_offline;

namespace {

bool parse(const std::string& s, WorkloadConfig* cfg, ConfigParseError* err) {
  return parse_workload_config(s.data(), s.size(), cfg, err);
}

// A sentinel config, so tests can prove a failed parse wrote nothing.
WorkloadConfig sentinel() {
  WorkloadConfig c;
  c.workers = 61;
  c.queue_capacity = 62;
  c.retry_max_attempts = 7;
  c.retry_base_delay_ms = 499;
  c.diag_records = 42;
  c.diag_text_limit = 99;
  c.buffer_bytes = 777;
  c.progress_allow_unknown = false;
  c.group_count = 1;
  std::strcpy(c.groups[0].name, "keep");
  c.groups[0].weight = 5;
  return c;
}

bool is_sentinel(const WorkloadConfig& c) {
  return c.workers == 61 && c.queue_capacity == 62 && c.retry_max_attempts == 7 && c.group_count == 1 &&
         c.retry_base_delay_ms == 499 && c.diag_records == 42 && c.diag_text_limit == 99 &&
         c.buffer_bytes == 777 && !c.progress_allow_unknown && c.groups[0].weight == 5 &&
         std::strcmp(c.groups[0].name, "keep") == 0 && c.groups[1].name[0] == '\0' &&
         c.groups[1].weight == 0;
}

const char* kMinimal = "workers = 4\nqueue_capacity = 16\n";

void minimal_config_gets_defaults() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  CHECK(parse(kMinimal, &c, &e));
  CHECK(e.code == ConfigError::None);
  CHECK(c.workers == 4 && c.queue_capacity == 16);
  CHECK(c.retry_max_attempts == 3 && c.retry_base_delay_ms == 100);
  CHECK(c.diag_records == 64 && c.diag_text_limit == 96 && c.buffer_bytes == 65536);
  CHECK(c.progress_allow_unknown && c.group_count == 0);
}

void full_config_with_comments_crlf_and_groups() {
  const std::string text =
      "# synthetic workload\r\n"
      "workers=8   # inline comment\r\n"
      "\tqueue_capacity = 4096\r\n"
      "\r\n"
      "retry.max_attempts = 0\n"
      "retry.base_delay_ms = 600000\n"
      "diag.records = 1\n"
      "diag.text_limit = 256\n"
      "buffer.bytes = 16777216\n"
      "progress.allow_unknown = false\n"
      "group = alpha 10\n"
      "group = beta_2   1000\n";
  WorkloadConfig c;
  ConfigParseError e;
  CHECK(parse(text, &c, &e));
  CHECK(c.workers == 8 && c.queue_capacity == 4096 && c.retry_max_attempts == 0);
  CHECK(c.retry_base_delay_ms == 600000 && c.buffer_bytes == 16777216 && !c.progress_allow_unknown);
  CHECK(c.group_count == 2 && std::strcmp(c.groups[1].name, "beta_2") == 0 && c.groups[1].weight == 1000);
}

void missing_required_key_writes_nothing() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  CHECK(!parse("workers = 4\n", &c, &e));
  CHECK(e.code == ConfigError::MissingRequired && e.line == 0);
  CHECK(is_sentinel(c));
}

void error_on_last_line_writes_nothing() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  CHECK(!parse(std::string(kMinimal) + "retry.max_attempts = 17\n", &c, &e));
  CHECK(e.code == ConfigError::OutOfRange && e.line == 3);
  CHECK(is_sentinel(c));  // the valid lines before it changed nothing either
}

void range_boundaries() {
  WorkloadConfig c;
  ConfigParseError e;
  CHECK(!parse("workers = 0\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::OutOfRange);
  CHECK(!parse("workers = 65\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::OutOfRange);
  CHECK(parse("workers = 64\nqueue_capacity = 1\n", &c, &e) && c.workers == 64);
  CHECK(!parse("workers = 4\nqueue_capacity = 99999999999999999999999\n", &c, &e));
  CHECK(e.code == ConfigError::OutOfRange && e.line == 2);  // huge digit strings never overflow
}

void malformed_numbers_and_booleans() {
  WorkloadConfig c;
  ConfigParseError e;
  CHECK(!parse("workers = 04\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::BadNumber);
  CHECK(!parse("workers = -4\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::BadNumber);
  CHECK(!parse("workers = 4x\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::BadNumber);
  CHECK(!parse("workers = 4 5\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::ExtraTokens);
  CHECK(!parse(std::string(kMinimal) + "progress.allow_unknown = yes\n", &c, &e));
  CHECK(e.code == ConfigError::BadBoolean);
  CHECK(!parse("workers =\nqueue_capacity = 1\n", &c, &e) && e.code == ConfigError::EmptyValue);
}

void structural_errors() {
  WorkloadConfig c;
  ConfigParseError e;
  CHECK(!parse("workers 4\n", &c, &e) && e.code == ConfigError::MissingEquals && e.line == 1);
  CHECK(!parse(" = 4\n", &c, &e) && e.code == ConfigError::EmptyKey);
  CHECK(!parse(std::string(kMinimal) + "threads = 4\n", &c, &e) && e.code == ConfigError::UnknownKey);
  CHECK(!parse(std::string(kMinimal) + "workers = 5\n", &c, &e) && e.code == ConfigError::DuplicateKey);
  CHECK(e.line == 3);
}

void group_rules() {
  WorkloadConfig c;
  ConfigParseError e;
  const std::string base(kMinimal);
  CHECK(!parse(base + "group = Alpha 1\n", &c, &e) && e.code == ConfigError::BadGroupName);
  CHECK(!parse(base + "group = abcdefghijklmnopq 1\n", &c, &e) && e.code == ConfigError::BadGroupName);
  CHECK(!parse(base + "group = a 0\n", &c, &e) && e.code == ConfigError::OutOfRange);
  CHECK(!parse(base + "group = a\n", &c, &e) && e.code == ConfigError::EmptyValue);
  CHECK(!parse(base + "group = a 1 2\n", &c, &e) && e.code == ConfigError::ExtraTokens);
  CHECK(!parse(base + "group = a 1\ngroup = a 2\n", &c, &e) && e.code == ConfigError::DuplicateGroup);
  std::string nine = base;
  for (int i = 0; i < 9; ++i) nine += "group = g" + std::to_string(i) + " 1\n";
  CHECK(!parse(nine, &c, &e) && e.code == ConfigError::TooManyGroups && e.line == 11);
}

void byte_and_size_limits() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  std::string bad = kMinimal;
  bad += "# caf\xC3\xA9\n";  // non-ASCII inside a comment is still refused
  CHECK(!parse(bad, &c, &e) && e.code == ConfigError::NonAsciiByte && e.line == 3);
  std::string nul = "workers = 4";
  nul.push_back('\0');
  nul += "\nqueue_capacity = 1\n";
  CHECK(!parse(nul, &c, &e) && e.code == ConfigError::NonAsciiByte);
  CHECK(!parse(std::string(kMinimal) + "#" + std::string(kMaxConfigLineLength, 'x') + "\n", &c, &e));
  CHECK(e.code == ConfigError::LineTooLong);
  std::string many = kMinimal;
  for (std::size_t i = 0; i < kMaxConfigLines; ++i) many += "\n";
  CHECK(!parse(many, &c, &e) && e.code == ConfigError::TooManyLines);
  CHECK(!parse(std::string(kMaxConfigBytes + 1, '#'), &c, &e) && e.code == ConfigError::InputTooLarge);
  CHECK(is_sentinel(c));
}

void null_arguments_are_refused() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  CHECK(!parse_workload_config(nullptr, 5, &c, &e) && e.code == ConfigError::InvalidArgument);
  CHECK(!parse_workload_config(kMinimal, std::strlen(kMinimal), nullptr, &e));
  CHECK(is_sentinel(c));
}

void line_endings_and_null_contract() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  CHECK(!parse("workers=4\nqueue_capacity=16\r", &c, &e));
  CHECK(e.code == ConfigError::NonAsciiByte && e.line == 2 && is_sentinel(c));
  CHECK(!parse(std::string(kMinimal) + "# comment\r", &c, &e));
  CHECK(e.code == ConfigError::NonAsciiByte && e.line == 3 && is_sentinel(c));
  CHECK(!parse(std::string(kMinimal) + "# comment\r\r\n", &c, &e));
  CHECK(e.code == ConfigError::NonAsciiByte && e.line == 3 && is_sentinel(c));
  CHECK(!parse(std::string(kMinimal) + "# embedded\rCR\n", &c, &e));
  CHECK(e.code == ConfigError::NonAsciiByte && e.line == 3 && is_sentinel(c));
  CHECK(!parse_workload_config(nullptr, 0, &c, &e));
  CHECK(e.code == ConfigError::MissingRequired && e.line == 0 && is_sentinel(c));
  CHECK(!parse_workload_config(nullptr, 0, nullptr, nullptr));
  CHECK(!parse_workload_config(nullptr, 1, &c, nullptr) && is_sentinel(c));
  CHECK(parse("workers=4\r\nqueue_capacity=16", &c, &e));
  CHECK(e.code == ConfigError::None && e.line == 0);
  const char exact[] = {'w','o','r','k','e','r','s','=','1','\n','q','u','e','u','e','_','c','a','p','a','c','i','t','y','=','1'};
  CHECK(parse_workload_config(exact, sizeof exact, &c, nullptr));
  CHECK(c.workers == 1 && c.queue_capacity == 1);
}

void exact_capacity_success_and_transaction() {
  WorkloadConfig c = sentinel();
  ConfigParseError e;
  std::string exact = kMinimal;
  while (kMaxConfigBytes - exact.size() > kMaxConfigLineLength + 1) {
    exact += "#" + std::string(kMaxConfigLineLength - 1, 'a') + "\n";
  }
  const auto remain = kMaxConfigBytes - exact.size();
  if (remain != 0) exact += "#" + std::string(remain - 1, 'z');
  CHECK(exact.size() == kMaxConfigBytes && parse(exact, &c, &e));
  c = sentinel();
  CHECK(!parse(exact + "\n", &c, &e));
  CHECK(e.code == ConfigError::InputTooLarge && e.line == 0 && is_sentinel(c));
  std::string lines = kMinimal;
  lines += std::string(kMaxConfigLines - 2, '\n');
  CHECK(parse(lines, &c, &e));
  c = sentinel();
  CHECK(!parse(lines + "\n", &c, &e));
  CHECK(e.code == ConfigError::TooManyLines && e.line == kMaxConfigLines + 1 && is_sentinel(c));
  CHECK(parse(std::string(kMinimal) + "#" + std::string(kMaxConfigLineLength - 1, 'x') + "\r\n", &c, &e));
  c = sentinel();
  CHECK(!parse(std::string(kMinimal) + "#" + std::string(kMaxConfigLineLength, 'x') + "\r\n", &c, &e));
  CHECK(e.code == ConfigError::LineTooLong && e.line == 3 && is_sentinel(c));
  std::string groups = kMinimal;
  groups += "group=abcdefghijklmnop 1000\n";
  for (std::size_t i = 1; i < kMaxConfigGroups; ++i) groups += "group=g" + std::to_string(i) + " 1\n";
  CHECK(parse(groups, &c, &e) && c.group_count == kMaxConfigGroups);
  CHECK(c.groups[0].weight == 1000 && std::strcmp(c.groups[0].name, "abcdefghijklmnop") == 0);
}

const offline_test::TestCase kCases[] = {
    OFFLINE_TEST(minimal_config_gets_defaults),
    OFFLINE_TEST(full_config_with_comments_crlf_and_groups),
    OFFLINE_TEST(missing_required_key_writes_nothing),
    OFFLINE_TEST(error_on_last_line_writes_nothing),
    OFFLINE_TEST(range_boundaries),
    OFFLINE_TEST(malformed_numbers_and_booleans),
    OFFLINE_TEST(structural_errors),
    OFFLINE_TEST(group_rules),
    OFFLINE_TEST(byte_and_size_limits),
    OFFLINE_TEST(null_arguments_are_refused),
    OFFLINE_TEST(line_endings_and_null_contract),
    OFFLINE_TEST(exact_capacity_success_and_transaction),
};

}  // namespace

int main() { return offline_test::run_all(kCases, sizeof kCases / sizeof kCases[0], "workload_config"); }
