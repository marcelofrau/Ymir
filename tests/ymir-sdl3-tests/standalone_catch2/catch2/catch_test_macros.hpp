#pragma once
// Minimal standalone Catch2 macro shim used only by scripts/uwp/run-tests.ps1 when compiling
// Ymir's port-owned Catch2 tests directly with clang++ (CMake/vcpkg uses real Catch2).

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace catch_shim {

struct TestCase {
    const char *name;
    const char *tags;
    void (*fn)();
};

inline std::vector<TestCase> &Registry() {
    static std::vector<TestCase> cases;
    return cases;
}

inline int &Failures() {
    static int count = 0;
    return count;
}

struct Registrar {
    Registrar(const char *name, const char *tags, void (*fn)()) {
        Registry().push_back({name, tags, fn});
    }
};

struct RequireAbort {};

inline void CheckExpr(bool ok, const char *expr, const char *file, int line, bool fatal) {
    if (!ok) {
        std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
        ++Failures();
        if (fatal) {
            throw RequireAbort{};
        }
    }
}

} // namespace catch_shim

#define CATCH_SHIM_CONCAT_IMPL(a, b) a##b
#define CATCH_SHIM_CONCAT(a, b) CATCH_SHIM_CONCAT_IMPL(a, b)

#define TEST_CASE(name, ...)                                                                        \
    static void CATCH_SHIM_CONCAT(catch_shim_test_, __LINE__)();                                    \
    static ::catch_shim::Registrar CATCH_SHIM_CONCAT(catch_shim_reg_, __LINE__)(                    \
        name, "" __VA_ARGS__, &CATCH_SHIM_CONCAT(catch_shim_test_, __LINE__));                      \
    static void CATCH_SHIM_CONCAT(catch_shim_test_, __LINE__)()

#define SECTION(name) if (true)

#define CHECK(...) ::catch_shim::CheckExpr(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__, false)
#define CHECK_FALSE(...) ::catch_shim::CheckExpr(!static_cast<bool>(__VA_ARGS__), "!(" #__VA_ARGS__ ")", __FILE__, __LINE__, false)
#define REQUIRE(...) ::catch_shim::CheckExpr(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__, true)
#define REQUIRE_FALSE(...) ::catch_shim::CheckExpr(!static_cast<bool>(__VA_ARGS__), "!(" #__VA_ARGS__ ")", __FILE__, __LINE__, true)

#ifdef CATCH_SHIM_DEFINE_MAIN
int main() {
    int passed = 0;
    for (const auto &tc : ::catch_shim::Registry()) {
        const int before = ::catch_shim::Failures();
        try {
            tc.fn();
        } catch (const ::catch_shim::RequireAbort &) {
        } catch (const std::exception &e) {
            std::fprintf(stderr, "EXCEPTION in '%s': %s\n", tc.name, e.what());
            ++::catch_shim::Failures();
        }
        if (::catch_shim::Failures() == before) {
            ++passed;
        }
    }
    const int total = static_cast<int>(::catch_shim::Registry().size());
    if (::catch_shim::Failures() != 0) {
        std::fprintf(stderr, "FAILED: %d/%d test cases passed (%d assertion failures)\n", passed, total,
                     ::catch_shim::Failures());
        return 1;
    }
    std::printf("PASS: %d/%d test cases passed\n", passed, total);
    return 0;
}
#endif
