// diagnostic_ring.cpp: implementation of diagnostic_ring.hpp. C++17.
// In-memory offline data only; no external I/O or logging sink.
#include "diagnostic_ring.hpp"

#include <cstring>
#include <new>

#include "checked_math.hpp"

namespace mmrl_offline {

namespace {

void zero_records(DiagRecord* p, std::size_t n) noexcept {
  if (p != nullptr && n != 0) std::memset(static_cast<void*>(p), 0, n * sizeof(DiagRecord));
}

}  // namespace

const char* diag_status_name(DiagStatus s) noexcept {
  switch (s) {
    case DiagStatus::Ok: return "Ok";
    case DiagStatus::InvalidConfig: return "InvalidConfig";
    case DiagStatus::AllocationFailed: return "AllocationFailed";
    case DiagStatus::InvalidArgument: return "InvalidArgument";
    case DiagStatus::SequenceExhausted: return "SequenceExhausted";
  }
  return "?";
}

const char* diag_severity_name(DiagSeverity s) noexcept {
  switch (s) {
    case DiagSeverity::Debug: return "Debug";
    case DiagSeverity::Info: return "Info";
    case DiagSeverity::Warning: return "Warning";
    case DiagSeverity::Error: return "Error";
  }
  return "?";
}

bool diag_severity_valid(DiagSeverity s) noexcept {
  return static_cast<std::uint8_t>(s) <= static_cast<std::uint8_t>(DiagSeverity::Error);
}

DiagnosticRing::DiagnosticRing(const DiagRingConfig& cfg) noexcept : cfg_(cfg) {
  if (cfg.record_capacity == 0 || cfg.record_capacity > kMaxDiagRecords || cfg.text_limit == 0 ||
      cfg.text_limit > kMaxDiagText || cfg.first_sequence == 0) {
    status_ = DiagStatus::InvalidConfig;
    return;
  }
  ring_ = new (std::nothrow) DiagRecord[cfg.record_capacity];
  if (ring_ == nullptr) {
    status_ = DiagStatus::AllocationFailed;
    return;
  }
  zero_records(ring_, cfg.record_capacity);  // R6: every byte starts at zero
  next_seq_ = cfg.first_sequence;
}

DiagnosticRing::~DiagnosticRing() {
  if (ring_ != nullptr) {
    // Best-effort wipe; see the header. Not a security guarantee.
    volatile unsigned char* p = reinterpret_cast<volatile unsigned char*>(ring_);
    const std::size_t n = cfg_.record_capacity * sizeof(DiagRecord);
    for (std::size_t i = 0; i < n; ++i) p[i] = 0;
  }
  delete[] ring_;
}

DiagStatus DiagnosticRing::push(DiagSeverity severity, std::uint32_t source_id, std::int32_t code,
                                const char* text, std::size_t len, std::uint64_t* sequence_out) noexcept {
  if (status_ != DiagStatus::Ok) {
    saturating_increment(&c_.refused);
    return status_;
  }
  if (!diag_severity_valid(severity)) {  // R6
    saturating_increment(&c_.refused);
    return DiagStatus::InvalidArgument;
  }
  if (text == nullptr && len != 0) {
    saturating_increment(&c_.refused);
    return DiagStatus::InvalidArgument;
  }
  if (next_seq_ == ~std::uint64_t{0}) {  // the record after this one could not be numbered
    saturating_increment(&c_.refused);
    return DiagStatus::SequenceExhausted;
  }
  std::size_t slot;
  if (size_ < cfg_.record_capacity) {
    slot = (head_ + size_) % cfg_.record_capacity;
    ++size_;
  } else {
    slot = head_;  // overwrite the oldest
    head_ = (head_ + 1) % cfg_.record_capacity;
    saturating_increment(&c_.overwritten);
  }
  DiagRecord& r = ring_[slot];
  zero_records(&r, 1);  // R6: no byte of the previous record survives
  const std::size_t keep = len < cfg_.text_limit ? len : cfg_.text_limit;
  for (std::size_t i = 0; i < keep; ++i) {
    const unsigned char ch = static_cast<unsigned char>(text[i]);
    if (ch >= 0x20 && ch <= 0x7E) {
      r.text[i] = static_cast<char>(ch);
    } else {
      r.text[i] = '?';
      saturating_increment(&c_.sanitized_bytes);
    }
  }
  // r.text[keep] and every byte after it are already zero.
  r.text_len = static_cast<std::uint16_t>(keep);
  r.truncated = keep < len;
  if (r.truncated) saturating_increment(&c_.truncated);
  r.sequence = next_seq_;
  r.severity = severity;
  r.source_id = source_id;
  r.code = code;
  if (sequence_out != nullptr) *sequence_out = next_seq_;
  ++next_seq_;
  saturating_increment(&c_.pushed);
  c_.size = size_;
  return DiagStatus::Ok;
}

std::uint64_t DiagnosticRing::oldest_sequence() const noexcept {
  return size_ == 0 ? 0 : ring_[head_].sequence;
}

DiagStatus DiagnosticRing::copy_since(std::uint64_t since, DiagRecord* out, std::size_t cap,
                                      std::size_t* count, std::uint64_t* lost) const noexcept {
  if (status_ != DiagStatus::Ok) return status_;
  if (count == nullptr || (out == nullptr && cap != 0)) return DiagStatus::InvalidArgument;
  std::uint64_t lost_n = 0;
  const std::uint64_t oldest = (size_ == 0) ? next_seq_ : ring_[head_].sequence;
  const std::uint64_t floor = since < cfg_.first_sequence ? cfg_.first_sequence : since;
  if (floor < oldest) lost_n = oldest - floor;  // includes records removed by clear()
  std::size_t n = 0;
  for (std::size_t i = 0; i < size_ && n < cap; ++i) {
    const DiagRecord& r = ring_[(head_ + i) % cfg_.record_capacity];
    if (r.sequence >= since) {
      std::memcpy(static_cast<void*>(&out[n]), &r, sizeof(DiagRecord));  // R6: exact stored bytes
      ++n;
    }
  }
  *count = n;
  if (lost != nullptr) *lost = lost_n;
  return DiagStatus::Ok;
}

DiagStatus DiagnosticRing::copy_raw_slot(std::size_t slot_index, DiagRecord* out) const noexcept {
  if (status_ != DiagStatus::Ok) return status_;
  if (out == nullptr || slot_index >= cfg_.record_capacity) return DiagStatus::InvalidArgument;
  std::memcpy(static_cast<void*>(out), &ring_[slot_index], sizeof(DiagRecord));
  return DiagStatus::Ok;
}

void DiagnosticRing::clear() noexcept {
  if (status_ == DiagStatus::Ok) zero_records(ring_, cfg_.record_capacity);  // R6: every slot
  head_ = 0;
  size_ = 0;
  c_.size = 0;
}

}  // namespace mmrl_offline
