// workload_config.hpp: (9) bounded offline workload configuration parser for
// a documented simple ASCII format. C++17, inert configuration only; no I/O.
//
// FORMAT (workload config v1; documented here)
//  - Input is at most kMaxConfigBytes bytes of 7-bit ASCII. Any byte above
//    0x7E, or a control byte other than TAB, LF or CR, is an error.
//  - Lines end with LF (or end of input on the last line); a single CR right
//    before LF is ignored. A terminal bare CR or embedded CR is invalid. At
//    most kMaxConfigLines physical lines, each at most kMaxConfigLineLength
//    bytes excluding the line terminator. A final LF does not add a line.
//  - '#' starts a comment that runs to the end of the line. Blank lines and
//    comment-only lines are ignored. Spaces and tabs around tokens are ignored.
//  - Every other line is   key = value
//  - Scalar keys (each at most once; ranges inclusive):
//      workers                  1..64        required
//      queue_capacity           1..4096      required
//      retry.max_attempts       0..16        default 3
//      retry.base_delay_ms      0..600000    default 100
//      diag.records             1..4096      default 64
//      diag.text_limit          1..256       default 96
//      buffer.bytes             1..16777216  default 65536
//      progress.allow_unknown   true|false   default true
//  - Repeatable key:
//      group = <name> <weight>  name is 1..16 of [a-z0-9_], weight 1..1000,
//                               at most kMaxConfigGroups, names unique
//  - Numbers are unsigned decimal: digits only, no sign, and no leading zero
//    unless the number is 0.
//  - Anything else (unknown key, missing '=', extra tokens, a value out of
//    range, a duplicate scalar key, a duplicate group name, a missing
//    required key) is an error.
//
// Contract: parse_workload_config() parses into a private copy and writes
// *target only when the whole input is valid. On any error *target is left
// exactly as it was. When error is supplied, it names the first problem and its line (1-based;
// 0 for whole-input problems such as a missing required key). On success the
// optional error is reset to None/0. A null target is invalid; text may be
// null only when len is zero (empty input, thus missing required keys).
#ifndef MMRL_OFFLINE_WORKLOAD_CONFIG_HPP
#define MMRL_OFFLINE_WORKLOAD_CONFIG_HPP
#include <cstddef>
#include <cstdint>

namespace mmrl_offline {

constexpr std::size_t kMaxConfigBytes = 8192;
constexpr std::size_t kMaxConfigLines = 128;
constexpr std::size_t kMaxConfigLineLength = 120;
constexpr std::size_t kMaxConfigGroups = 8;
constexpr std::size_t kMaxGroupNameLength = 16;

enum class ConfigError : std::uint8_t {
  None = 0,
  InvalidArgument,
  InputTooLarge,
  TooManyLines,
  LineTooLong,
  NonAsciiByte,
  MissingEquals,
  EmptyKey,
  EmptyValue,
  UnknownKey,
  DuplicateKey,
  BadNumber,
  OutOfRange,
  BadBoolean,
  BadGroupName,
  DuplicateGroup,
  TooManyGroups,
  ExtraTokens,
  MissingRequired
};

const char* config_error_name(ConfigError e) noexcept;

struct ConfigGroup {
  char name[kMaxGroupNameLength + 1] = {};
  std::uint32_t weight = 0;
};

struct WorkloadConfig {
  std::uint32_t workers = 0;
  std::uint32_t queue_capacity = 0;
  std::uint32_t retry_max_attempts = 3;
  std::uint32_t retry_base_delay_ms = 100;
  std::uint32_t diag_records = 64;
  std::uint32_t diag_text_limit = 96;
  std::uint32_t buffer_bytes = 65536;
  bool progress_allow_unknown = true;
  ConfigGroup groups[kMaxConfigGroups];
  std::size_t group_count = 0;
};

struct ConfigParseError {
  ConfigError code = ConfigError::None;
  std::size_t line = 0;
};

// text points to len readable bytes (no terminator required); NUL is invalid.
// Output objects are independent and may not overlap the input.
bool parse_workload_config(const char* text, std::size_t len, WorkloadConfig* target,
                           ConfigParseError* error) noexcept;

}  // namespace mmrl_offline
#endif
