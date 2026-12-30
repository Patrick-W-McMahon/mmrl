// offline_test_harness.hpp: minimal test harness shared by the offline core tests.
// C++17. CHECK counts failures instead of
// using assert, so NDEBUG cannot disable a failure; the runner exits nonzero
// when any check fails.
#ifndef MMRL_OFFLINE_TEST_HARNESS_HPP
#define MMRL_OFFLINE_TEST_HARNESS_HPP
#include <cstddef>
#include <cstdio>

namespace offline_test {

inline int& failed_checks() {
  static int n = 0;
  return n;
}
inline int& case_failures() {
  static int n = 0;
  return n;
}

struct TestCase {
  const char* name;
  void (*fn)();
};

inline int run_all(const TestCase* cases, std::size_t count, const char* suite) {
  int failed_cases = 0;
  for (std::size_t i = 0; i < count; ++i) {
    case_failures() = 0;
    cases[i].fn();
    if (case_failures() == 0) {
      std::printf("PASS %s.%s\n", suite, cases[i].name);
    } else {
      ++failed_cases;
      std::printf("FAIL %s.%s\n", suite, cases[i].name);
    }
  }
  std::printf("SUMMARY suite=%s cases=%zu failed_cases=%d failed_checks=%d\n", suite, count,
              failed_cases, failed_checks());
  return failed_checks() == 0 ? 0 : 1;
}

}  // namespace offline_test

#define CHECK(cond)                                                        \
  do {                                                                     \
    if (!(cond)) {                                                         \
      ++offline_test::failed_checks();                                     \
      ++offline_test::case_failures();                                     \
      std::printf("  check failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
    }                                                                      \
  } while (0)

#define OFFLINE_TEST(fn) offline_test::TestCase{#fn, &fn}

#endif
