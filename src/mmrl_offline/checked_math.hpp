// checked_math.hpp: checked unsigned arithmetic shared by the offline core.
// C++17, standard library only. Offline arithmetic; no transport or media I/O.
#ifndef MMRL_OFFLINE_CHECKED_MATH_HPP
#define MMRL_OFFLINE_CHECKED_MATH_HPP
#include <cstdint>

namespace mmrl_offline {

// Each returns false for a null output or unrepresentable result,
// leaving any supplied output untouched.
bool checked_add(std::uint64_t a, std::uint64_t b, std::uint64_t* out) noexcept;
bool checked_mul(std::uint64_t a, std::uint64_t b, std::uint64_t* out) noexcept;
bool checked_sub(std::uint64_t a, std::uint64_t b, std::uint64_t* out) noexcept;

// floor(a * b / c) computed exactly with a 128-bit intermediate.
// false when out is null, c == 0 or the quotient does not fit in 64 bits.
bool mul_div_floor(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t* out) noexcept;

// Saturating increment, for statistics counters.
inline void saturating_increment(std::uint64_t* v) noexcept {
  if (v != nullptr && *v != ~std::uint64_t{0}) *v += 1;
}

}  // namespace mmrl_offline
#endif
