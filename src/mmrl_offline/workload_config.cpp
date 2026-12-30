// workload_config.cpp: implementation of workload_config.hpp. C++17.
// Inert bounded parser; no I/O or runtime configuration side effects.
#include "workload_config.hpp"

#include <cstring>

namespace mmrl_offline {

const char* config_error_name(ConfigError e) noexcept {
  switch (e) {
    case ConfigError::None: return "None";
    case ConfigError::InvalidArgument: return "InvalidArgument";
    case ConfigError::InputTooLarge: return "InputTooLarge";
    case ConfigError::TooManyLines: return "TooManyLines";
    case ConfigError::LineTooLong: return "LineTooLong";
    case ConfigError::NonAsciiByte: return "NonAsciiByte";
    case ConfigError::MissingEquals: return "MissingEquals";
    case ConfigError::EmptyKey: return "EmptyKey";
    case ConfigError::EmptyValue: return "EmptyValue";
    case ConfigError::UnknownKey: return "UnknownKey";
    case ConfigError::DuplicateKey: return "DuplicateKey";
    case ConfigError::BadNumber: return "BadNumber";
    case ConfigError::OutOfRange: return "OutOfRange";
    case ConfigError::BadBoolean: return "BadBoolean";
    case ConfigError::BadGroupName: return "BadGroupName";
    case ConfigError::DuplicateGroup: return "DuplicateGroup";
    case ConfigError::TooManyGroups: return "TooManyGroups";
    case ConfigError::ExtraTokens: return "ExtraTokens";
    case ConfigError::MissingRequired: return "MissingRequired";
  }
  return "?";
}

namespace {

struct Span {
  const char* p = nullptr;
  std::size_t n = 0;
  bool equals(const char* s) const noexcept {
    const std::size_t sl = std::strlen(s);
    return sl == n && std::memcmp(p, s, n) == 0;
  }
};

bool is_space(char c) noexcept { return c == ' ' || c == '\t'; }

Span trim(Span s) noexcept {
  while (s.n > 0 && is_space(s.p[0])) {
    ++s.p;
    --s.n;
  }
  while (s.n > 0 && is_space(s.p[s.n - 1])) --s.n;
  return s;
}

// Splits off the first whitespace-separated token; rest is trimmed.
Span next_token(Span* rest) noexcept {
  Span s = trim(*rest);
  std::size_t i = 0;
  while (i < s.n && !is_space(s.p[i])) ++i;
  Span tok{s.p, i};
  *rest = trim(Span{s.p + i, s.n - i});
  return tok;
}

ConfigError parse_u32(Span v, std::uint32_t lo, std::uint32_t hi, std::uint32_t* out) noexcept {
  if (v.n == 0) return ConfigError::EmptyValue;
  if (v.n > 1 && v.p[0] == '0') return ConfigError::BadNumber;  // no leading zeros
  std::uint64_t acc = 0;
  for (std::size_t i = 0; i < v.n; ++i) {
    const char c = v.p[i];
    if (c < '0' || c > '9') return ConfigError::BadNumber;
    acc = acc * 10 + static_cast<std::uint64_t>(c - '0');
    if (acc > hi) return ConfigError::OutOfRange;  // stops long before 64-bit overflow
  }
  if (acc < lo) return ConfigError::OutOfRange;
  *out = static_cast<std::uint32_t>(acc);
  return ConfigError::None;
}

struct ScalarKey {
  const char* name;
  std::uint32_t lo;
  std::uint32_t hi;
  std::uint32_t WorkloadConfig::*field;  // null for the boolean key
  bool required;
};

const ScalarKey kScalarKeys[] = {
    {"workers", 1, 64, &WorkloadConfig::workers, true},
    {"queue_capacity", 1, 4096, &WorkloadConfig::queue_capacity, true},
    {"retry.max_attempts", 0, 16, &WorkloadConfig::retry_max_attempts, false},
    {"retry.base_delay_ms", 0, 600000, &WorkloadConfig::retry_base_delay_ms, false},
    {"diag.records", 1, 4096, &WorkloadConfig::diag_records, false},
    {"diag.text_limit", 1, 256, &WorkloadConfig::diag_text_limit, false},
    {"buffer.bytes", 1, 16777216, &WorkloadConfig::buffer_bytes, false},
    {"progress.allow_unknown", 0, 0, nullptr, false},
};
constexpr std::size_t kScalarKeyCount = sizeof kScalarKeys / sizeof kScalarKeys[0];

ConfigError parse_group(Span value, WorkloadConfig* cfg) noexcept {
  Span rest = value;
  const Span name = next_token(&rest);
  const Span weight = next_token(&rest);
  if (name.n == 0 || weight.n == 0) return ConfigError::EmptyValue;
  if (rest.n != 0) return ConfigError::ExtraTokens;
  if (name.n > kMaxGroupNameLength) return ConfigError::BadGroupName;
  for (std::size_t i = 0; i < name.n; ++i) {
    const char c = name.p[i];
    const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_';
    if (!ok) return ConfigError::BadGroupName;
  }
  for (std::size_t g = 0; g < cfg->group_count; ++g)
    if (name.equals(cfg->groups[g].name)) return ConfigError::DuplicateGroup;
  if (cfg->group_count == kMaxConfigGroups) return ConfigError::TooManyGroups;
  std::uint32_t w = 0;
  const ConfigError e = parse_u32(weight, 1, 1000, &w);
  if (e != ConfigError::None) return e;
  ConfigGroup& slot = cfg->groups[cfg->group_count];
  std::memcpy(slot.name, name.p, name.n);
  slot.name[name.n] = '\0';
  slot.weight = w;
  ++cfg->group_count;
  return ConfigError::None;
}

ConfigError parse_line(Span line, WorkloadConfig* cfg, bool* seen) noexcept {
  // Strip the comment, then whitespace.
  for (std::size_t i = 0; i < line.n; ++i) {
    if (line.p[i] == '#') {
      line.n = i;
      break;
    }
  }
  line = trim(line);
  if (line.n == 0) return ConfigError::None;
  std::size_t eq = line.n;
  for (std::size_t i = 0; i < line.n; ++i) {
    if (line.p[i] == '=') {
      eq = i;
      break;
    }
  }
  if (eq == line.n) return ConfigError::MissingEquals;
  const Span key = trim(Span{line.p, eq});
  const Span value = trim(Span{line.p + eq + 1, line.n - eq - 1});
  if (key.n == 0) return ConfigError::EmptyKey;
  if (key.equals("group")) return parse_group(value, cfg);
  for (std::size_t k = 0; k < kScalarKeyCount; ++k) {
    const ScalarKey& sk = kScalarKeys[k];
    if (!key.equals(sk.name)) continue;
    if (seen[k]) return ConfigError::DuplicateKey;
    if (value.n == 0) return ConfigError::EmptyValue;
    for (std::size_t i = 0; i < value.n; ++i)
      if (is_space(value.p[i])) return ConfigError::ExtraTokens;
    if (sk.field == nullptr) {
      if (value.equals("true")) cfg->progress_allow_unknown = true;
      else if (value.equals("false")) cfg->progress_allow_unknown = false;
      else return ConfigError::BadBoolean;
    } else {
      std::uint32_t v = 0;
      const ConfigError e = parse_u32(value, sk.lo, sk.hi, &v);
      if (e != ConfigError::None) return e;
      cfg->*(sk.field) = v;
    }
    seen[k] = true;
    return ConfigError::None;
  }
  return ConfigError::UnknownKey;
}

}  // namespace

bool parse_workload_config(const char* text, std::size_t len, WorkloadConfig* target,
                           ConfigParseError* error) noexcept {
  ConfigParseError err;
  auto fail = [&](ConfigError code, std::size_t line) {
    err.code = code;
    err.line = line;
    if (error != nullptr) *error = err;
    return false;
  };
  if (target == nullptr || (text == nullptr && len != 0)) return fail(ConfigError::InvalidArgument, 0);
  if (len > kMaxConfigBytes) return fail(ConfigError::InputTooLarge, 0);

  WorkloadConfig work{};  // defaults; *target is not read or written until the end
  bool seen[kScalarKeyCount] = {};
  std::size_t line_no = 0;
  std::size_t pos = 0;
  while (pos < len) {
    std::size_t end = pos;
    while (end < len && text[end] != '\n') ++end;
    ++line_no;
    if (line_no > kMaxConfigLines) return fail(ConfigError::TooManyLines, line_no);
    std::size_t n = end - pos;
    if (end < len && n > 0 && text[pos + n - 1] == '\r') --n;
    if (n > kMaxConfigLineLength) return fail(ConfigError::LineTooLong, line_no);
    for (std::size_t i = 0; i < n; ++i) {
      const unsigned char c = static_cast<unsigned char>(text[pos + i]);
      if (c > 0x7E || (c < 0x20 && c != '\t')) return fail(ConfigError::NonAsciiByte, line_no);
    }
    const ConfigError e = parse_line(Span{text + pos, n}, &work, seen);
    if (e != ConfigError::None) return fail(e, line_no);
    pos = end + 1;  // past the LF (or past the end)
  }
  for (std::size_t k = 0; k < kScalarKeyCount; ++k)
    if (kScalarKeys[k].required && !seen[k]) return fail(ConfigError::MissingRequired, 0);

  *target = work;  // the only write to *target
  if (error != nullptr) *error = ConfigParseError{};
  return true;
}

}  // namespace mmrl_offline
