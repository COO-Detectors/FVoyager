#pragma once
// Minimal test helpers: CHECK macros that count failures, so each test file
// is a plain executable returning non-zero on failure (run by ctest).
//
// A test that cannot run here calls skip(): it is named in the output, and
// ctest reports the executable as skipped. With FV_TEST_NO_SKIPS set, as in
// CI, a skipped test fails.

#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>

namespace fv::test {

inline int& failureCount() {
    static int count = 0;
    return count;
}

inline void fail(const char* file, int line, const std::string& what) {
    ++failureCount();
    std::cerr << file << ":" << line << ": FAILED: " << what << "\n";
}

/// What an executable returns if nothing failed but tests were skipped
/// (ctest's SKIP_RETURN_CODE, tests/CMakeLists.txt).
constexpr int kSkipped = 77;

inline int& skipCount() {
    static int count = 0;
    return count;
}

struct Skip {
    std::string why;
};

/// Leaves the test, which cannot run here (or no further).
[[noreturn]] inline void skip(const std::string& why) { throw Skip{why}; }

inline bool skipsFail() {
    const char* set = std::getenv("FV_TEST_NO_SKIPS");
    return set && *set && std::string(set) != "0";
}

/// Runs one test function, catching exceptions as failures.
template <typename Fn>
void run(const char* name, Fn&& fn) {
    const int before = failureCount();
    try {
        fn();
    } catch (const Skip& s) {
        if (skipsFail()) {
            fail(name, 0, "skipped, with FV_TEST_NO_SKIPS set: " + s.why);
        } else if (failureCount() == before) {
            ++skipCount();
            std::cout << "[skip] " << name << ": " << s.why << "\n";
            return;
        }
    } catch (const std::exception& e) {
        fail(name, 0, std::string("unexpected exception: ") + e.what());
    }
    std::cout << (failureCount() == before ? "[ ok ] " : "[FAIL] ") << name << "\n";
}

inline int report() {
    if (failureCount() == 0 && skipCount() > 0) {
        std::cout << skipCount() << " test(s) skipped, the others passed\n";
        return kSkipped;
    }
    if (failureCount() == 0) {
        std::cout << "all tests passed\n";
        return 0;
    }
    std::cerr << failureCount() << " check(s) failed\n";
    return 1;
}

} // namespace fv::test

#define FV_CHECK(cond)                                                       \
    do {                                                                     \
        if (!(cond)) ::fv::test::fail(__FILE__, __LINE__, #cond);            \
    } while (0)

#define FV_CHECK_NEAR(a, b, tol)                                                                        \
    do {                                                                                                \
        const double fv_a_ = static_cast<double>(a), fv_b_ = static_cast<double>(b);                    \
        if (!(std::abs(fv_a_ - fv_b_) <= (tol)))                                                        \
            ::fv::test::fail(__FILE__, __LINE__,                                                        \
                             std::string(#a " ~= " #b ": ") + std::to_string(fv_a_) + " vs " +           \
                                 std::to_string(fv_b_));                                                \
    } while (0)

#define FV_CHECK_THROWS(expr, ExceptionType)                                              \
    do {                                                                                  \
        bool fv_thrown_ = false;                                                          \
        try {                                                                             \
            (void)(expr);                                                                 \
        } catch (const ExceptionType&) {                                                  \
            fv_thrown_ = true;                                                            \
        }                                                                                 \
        if (!fv_thrown_) ::fv::test::fail(__FILE__, __LINE__, #expr " did not throw " #ExceptionType); \
    } while (0)
