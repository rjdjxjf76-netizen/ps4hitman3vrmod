#pragma once

#include <cmath>
#include <cstdio>
#include <vector>

namespace tf {

struct Test {
    const char* name;
    void (*fn)();
};

inline std::vector<Test>& Registry() {
    static std::vector<Test> tests;
    return tests;
}

inline int& Failures() {
    static int failures = 0;
    return failures;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) { Registry().push_back({name, fn}); }
};

}  // namespace tf

#define TEST(name)                                       \
    static void name();                                  \
    static tf::Registrar registrar_##name(#name, name);  \
    static void name()

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);    \
            ++tf::Failures();                                                \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                              \
    do {                                                                                   \
        const double va_ = static_cast<double>(a);                                         \
        const double vb_ = static_cast<double>(b);                                         \
        if (!(std::fabs(va_ - vb_) <= static_cast<double>(eps))) {                         \
            std::printf("  FAIL %s:%d  %s ~ %s  (%.6f vs %.6f)\n", __FILE__, __LINE__, #a, \
                        #b, va_, vb_);                                                     \
            ++tf::Failures();                                                              \
        }                                                                                  \
    } while (0)
