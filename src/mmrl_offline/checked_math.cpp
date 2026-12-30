// checked_math.cpp: implementation of checked_math.hpp. C++17.
// Offline arithmetic; no transport or media I/O.
#include "mmrl_offline/checked_math.hpp"

namespace mmrl_offline {

namespace {

struct U128 {
  std::uint64_t hi = 0;
  std::uint64_t lo = 0;
};

U128 mul_full(std::uint64_t a, std::uint64_t b) noexcept {
  const std::uint64_t mask = 0xFFFFFFFFull;
  const std::uint64_t a_lo = a & mask, a_hi = a >> 32;
  const std::uint64_t b_lo = b & mask, b_hi = b >> 32;
  const std::uint64_t p0 = a_lo * b_lo;
  const std::uint64_t p1 = a_lo * b_hi;
  const std::uint64_t p2 = a_hi * b_lo;
  const std::uint64_t p3 = a_hi * b_hi;
  const std::uint64_t mid = (p0 >> 32) + (p1 & mask) + (p2 & mask);  // < 3 * 2^32
  U128 r;
  r.lo = (p0 & mask) | (mid << 32);
  r.hi = p3 + (p1 >> 32) + (p2 >> 32) + (mid >> 32);  // fits: the product is < 2^128
  return r;
}

}  // namespace

bool checked_add(std::uint64_t a, std::uint64_t b, std::uint64_t* out) noexcept {
  if (out == nullptr) return false;
  if (a > ~std::uint64_t{0} - b) return false;
  *out = a + b;
  return true;
}

bool checked_mul(std::uint64_t a, std::uint64_t b, std::uint64_t* out) noexcept {
  if (out == nullptr) return false;
  if (a != 0 && b > ~std::uint64_t{0} / a) return false;
  *out = a * b;
  return true;
}

bool checked_sub(std::uint64_t a, std::uint64_t b, std::uint64_t* out) noexcept {
  if (out == nullptr) return false;
  if (b > a) return false;
  *out = a - b;
  return true;
}

bool mul_div_floor(std::uint64_t a, std::uint64_t b, std::uint64_t c, std::uint64_t* out) noexcept {
  if (out == nullptr) return false;
  if (c == 0) return false;
  const U128 n = mul_full(a, b);
  if (n.hi >= c) return false;  // the quotient would need more than 64 bits
  // Restoring long division of the 128-bit n by the 64-bit c, one bit at a time.
  std::uint64_t rem = n.hi;  // rem < c holds throughout
  std::uint64_t q = 0;
  for (int i = 63; i >= 0; --i) {
    const bool carry = (rem >> 63) != 0;
    rem = (rem << 1) | ((n.lo >> i) & 1u);
    q <<= 1;
    if (carry || rem >= c) {
      rem -= c;  // with carry, the true value is rem + 2^64 >= c; unsigned wrap gives the right rem
      q |= 1u;
    }
  }
  *out = q;
  return true;
}

}  // namespace mmrl_offline
