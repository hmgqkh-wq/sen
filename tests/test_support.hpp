#pragma once

#include <cstdlib>
#include <iostream>
#include <string_view>

inline int g_failed_tests = 0;
inline int g_passed_tests = 0;

#define RIFT_CHECK(condition)                                                     \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::cerr << __FILE__ << ':' << __LINE__                              \
                      << ": CHECK failed: " #condition << '\n';                 \
            ++g_failed_tests;                                                     \
            return;                                                               \
        }                                                                         \
    } while (false)

#define RIFT_TEST(name) void name()
#define RIFT_RUN(name)                                                            \
    do {                                                                          \
        const int before = g_failed_tests;                                        \
        name();                                                                    \
        if (g_failed_tests == before) {                                            \
            ++g_passed_tests;                                                     \
        }                                                                         \
    } while (false)
