#pragma once

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace mokz_test {

struct TestRegistry {
    struct Entry {
        std::string name;
        void (*fn)();
    };

    static std::vector<Entry>& entries() {
        static std::vector<Entry> list;
        return list;
    }

    static int& failures() {
        static int count = 0;
        return count;
    }

    static int runAll() {
        int passed = 0;
        int failed = 0;
        for (const auto& e : entries()) {
            const int before = failures();
            try {
                e.fn();
            } catch (const std::exception& ex) {
                ++failures();
                std::cerr << "[FAIL] " << e.name << ": uncaught exception: " << ex.what() << "\n";
            } catch (...) {
                ++failures();
                std::cerr << "[FAIL] " << e.name << ": uncaught unknown exception\n";
            }
            if (failures() == before) {
                ++passed;
                std::cout << "[PASS] " << e.name << "\n";
            } else {
                ++failed;
                std::cerr << "[FAIL] " << e.name << "\n";
            }
        }
        std::cout << "Summary: " << passed << " passed, " << failed << " failed.\n";
        return failed == 0 ? 0 : 1;
    }
};

struct Registrar {
    Registrar(const char* name, void (*fn)()) {
        TestRegistry::entries().push_back({name, fn});
    }
};

} // namespace mokz_test

#define MOKZ_TEST(name)                                                       \
    static void test_##name();                                                \
    static ::mokz_test::Registrar reg_##name(#name, &test_##name);            \
    static void test_##name()

#define EXPECT_TRUE(cond)                                                     \
    do {                                                                      \
        if (!(cond)) {                                                        \
            ++::mokz_test::TestRegistry::failures();                          \
            std::cerr << "  " << __FILE__ << ":" << __LINE__                  \
                      << ": EXPECT_TRUE(" #cond ") failed\n";                 \
        }                                                                     \
    } while (0)

#define EXPECT_FALSE(cond) EXPECT_TRUE(!(cond))

#define EXPECT_EQ(a, b)                                                       \
    do {                                                                      \
        const auto& _va = (a);                                                \
        const auto& _vb = (b);                                                \
        if (!(_va == _vb)) {                                                  \
            ++::mokz_test::TestRegistry::failures();                          \
            std::cerr << "  " << __FILE__ << ":" << __LINE__                  \
                      << ": EXPECT_EQ(" #a ", " #b ") failed\n";              \
        }                                                                     \
    } while (0)

#define EXPECT_NEAR(a, b, eps)                                                \
    do {                                                                      \
        const double _da = static_cast<double>(a);                            \
        const double _db = static_cast<double>(b);                            \
        if (std::fabs(_da - _db) > static_cast<double>(eps)) {                \
            ++::mokz_test::TestRegistry::failures();                          \
            std::cerr << "  " << __FILE__ << ":" << __LINE__                  \
                      << ": EXPECT_NEAR(" #a ", " #b ") diff="                \
                      << std::fabs(_da - _db) << "\n";                        \
        }                                                                     \
    } while (0)

#define MOKZ_TEST_MAIN()                                                      \
    int main() { return ::mokz_test::TestRegistry::runAll(); }
