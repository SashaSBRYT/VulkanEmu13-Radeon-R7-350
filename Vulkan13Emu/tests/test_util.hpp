#pragma once
// Minimal test harness. Unlike assert(), CHECK is active in Release builds.
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>
#include <vector>

namespace t {

template <class Handle>
Handle fake_handle(std::uintptr_t value) {
    if constexpr (std::is_pointer_v<Handle>) return reinterpret_cast<Handle>(value);
    else return static_cast<Handle>(value);
}

struct Registry {
    struct Case { const char* name; std::function<void()> fn; };
    std::vector<Case> cases;
    int failures = 0;
    int checks = 0;
    static Registry& get() { static Registry r; return r; }
};

struct Reg {
    Reg(const char* n, std::function<void()> f) { Registry::get().cases.push_back({n, std::move(f)}); }
};

inline void fail(const char* expr, const char* file, int line) {
    ++Registry::get().failures;
    std::fprintf(stderr, "    FAIL %s:%d: %s\n", file, line, expr);
}

inline int run_all(const char* suite) {
    auto& r = Registry::get();
    for (auto& c : r.cases) {
        int before = r.failures;
        c.fn();
        std::printf("[%s] %s %s\n", r.failures == before ? " OK " : "FAIL", suite, c.name);
    }
    std::printf("%s: %zu cases, %d checks, %d failures\n", suite, r.cases.size(), r.checks, r.failures);
    return r.failures ? 1 : 0;
}

inline void set_env(const char* k, const char* v) {
#if defined(_WIN32)
    _putenv_s(k, v ? v : "");
#else
    if (v) setenv(k, v, 1); else unsetenv(k);
#endif
}

} // namespace t

#define TEST(name) \
    static void name(); \
    static ::t::Reg reg_##name(#name, name); \
    static void name()

#define CHECK(expr) \
    do { ++::t::Registry::get().checks; if (!(expr)) ::t::fail(#expr, __FILE__, __LINE__); } while (0)
