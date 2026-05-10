#pragma once

// Minimal custom test runner. Each test executable defines a list of cases
// using the FIGGIE_TEST_CASE macro and runs them in main(). A test case fails
// by calling FIGGIE_REQUIRE / FIGGIE_REQUIRE_EQ — failures throw a
// std::runtime_error so the runner can report and continue with the next.

#include <cstdint>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace figgie_test {

struct TestCase {
    const char* name;
    void (*fn)();
};

struct Registry {
    std::vector<TestCase> cases;
    static Registry& instance() {
        static Registry r;
        return r;
    }
};

struct AutoRegister {
    AutoRegister(const char* name, void (*fn)()) {
        Registry::instance().cases.push_back({name, fn});
    }
};

// Detect whether `os << v` is well-formed.
template <typename, typename = void>
struct is_streamable : std::false_type {};

template <typename T>
struct is_streamable<T, std::void_t<decltype(std::declval<std::ostream&>() << std::declval<const T&>())>>
    : std::true_type {};

// Print helper:
//   * enums  -> print the underlying integer
//   * streamable types -> use operator<<
//   * everything else  -> "<unprintable>"
template <typename T>
auto stringify(const T& value)
    -> std::enable_if_t<std::is_enum_v<T>, std::string> {
    std::ostringstream os;
    os << static_cast<long long>(value);
    return os.str();
}

template <typename T>
auto stringify(const T& value)
    -> std::enable_if_t<!std::is_enum_v<T> && is_streamable<T>::value, std::string> {
    std::ostringstream os;
    os << value;
    return os.str();
}

template <typename T>
auto stringify(const T& /*value*/)
    -> std::enable_if_t<!std::is_enum_v<T> && !is_streamable<T>::value, std::string> {
    return std::string("<unprintable>");
}

inline int run_all(int /*argc*/, char** /*argv*/) {
    int passed = 0;
    int failed = 0;
    for (const auto& tc : Registry::instance().cases) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
            ++passed;
        } catch (const std::exception& ex) {
            std::cout << "[FAIL] " << tc.name << ": " << ex.what() << "\n";
            ++failed;
        }
    }
    std::cout << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace figgie_test

#define FIGGIE_CONCAT_INNER(a, b) a##b
#define FIGGIE_CONCAT(a, b) FIGGIE_CONCAT_INNER(a, b)

#define FIGGIE_TEST_CASE(name)                                                \
    static void FIGGIE_CONCAT(figgie_test_fn_, __LINE__)();                    \
    static ::figgie_test::AutoRegister                                         \
        FIGGIE_CONCAT(figgie_test_reg_, __LINE__)(                             \
            name, &FIGGIE_CONCAT(figgie_test_fn_, __LINE__));                  \
    static void FIGGIE_CONCAT(figgie_test_fn_, __LINE__)()

#define FIGGIE_REQUIRE(expr)                                                  \
    do {                                                                       \
        if (!(expr)) {                                                         \
            std::ostringstream _os;                                            \
            _os << "REQUIRE failed: " #expr                                    \
                << " at " << __FILE__ << ":" << __LINE__;                      \
            throw std::runtime_error(_os.str());                               \
        }                                                                      \
    } while (0)

#define FIGGIE_REQUIRE_EQ(a, b)                                               \
    do {                                                                       \
        const auto _aval = (a);                                                \
        const auto _bval = (b);                                                \
        if (!(_aval == _bval)) {                                               \
            std::ostringstream _os;                                            \
            _os << "REQUIRE_EQ failed: " #a " == " #b                          \
                << " (lhs=" << ::figgie_test::stringify(_aval)                 \
                << ", rhs=" << ::figgie_test::stringify(_bval) << ")"          \
                << " at " << __FILE__ << ":" << __LINE__;                      \
            throw std::runtime_error(_os.str());                               \
        }                                                                      \
    } while (0)

#define FIGGIE_TEST_MAIN()                                                    \
    int main(int argc, char** argv) { return ::figgie_test::run_all(argc, argv); }
