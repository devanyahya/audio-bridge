// Copyright (C) 2026 the copyright holder named in README.md
// SPDX-License-Identifier: GPL-3.0-only

// All a test needs. TEST(name) { ... } adds a test. CHECK goes on after a failure,
// REQUIRE leaves the test.

#pragma once

#include <cstdio>
#include <functional>
#include <vector>

namespace check {

struct Stop {};

struct Test {
    const char* name;
    void (*run)();
};

inline std::vector<Test>& tests() {
    static std::vector<Test> all;
    return all;
}

inline int& failures() {
    static int count = 0;
    return count;
}

struct Add {
    Add(const char* name, void (*run)()) { tests().push_back({name, run}); }
};

inline bool that(bool good, const char* what, const char* file, int line) {
    if (good) return true;
    ++failures();
    const char* shortName = file;
    for (const char* c = file; *c; ++c) {
        if (*c == '/' || *c == '\\') shortName = c + 1;
    }
    std::printf("    %s:%d: not true: %s\n", shortName, line, what);
    std::fflush(stdout);
    return false;
}

}  // namespace check

#define TEST(name)                                     \
    static void name();                                \
    static const check::Add name##Added(#name, &name); \
    static void name()

#define CHECK(...) check::that(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)
#define REQUIRE(...) \
    if (!check::that(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)) throw check::Stop()
