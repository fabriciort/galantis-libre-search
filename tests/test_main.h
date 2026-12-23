// A minimal assertion harness so the C++ test suite mirrors the Python
// unittest suite without pulling in a framework dependency.
#pragma once

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace search_test {

inline int failures = 0;
inline int checks = 0;

inline void fail(const char* file, int line, const std::string& message)
{
    ++failures;
    std::cerr << file << ":" << line << ": " << message << "\n";
}

template <typename T>
std::string describe(const T& value)
{
    std::ostringstream stream;
    stream << value;
    return stream.str();
}

inline std::string describe(bool value) { return value ? "true" : "false"; }
inline std::string describe(const std::string& value) { return '"' + value + '"'; }
inline std::string describe(const std::vector<std::string>& values)
{
    std::string out = "[";
    for (size_t i = 0; i < values.size(); ++i) {
        if (i)
            out += ", ";
        out += describe(values[i]);
    }
    out += "]";
    return out;
}

template <typename A, typename B>
void check_equal(const char* file, int line, const char* left_text, const char* right_text,
                 const A& left, const B& right)
{
    ++checks;
    if (!(left == right)) {
        fail(file, line, std::string(left_text) + " == " + right_text + " (left " + describe(left)
                            + ", right " + describe(right) + ")");
    }
}

inline void check_true(const char* file, int line, const char* expression, bool value)
{
    ++checks;
    if (!value)
        fail(file, line, std::string("expected: ") + expression);
}

inline void check_false(const char* file, int line, const char* expression, bool value)
{
    ++checks;
    if (value)
        fail(file, line, std::string("expected not: ") + expression);
}

template <typename Function>
void check_throws(const char* file, int line, const char* expression, Function function)
{
    ++checks;
    try {
        function();
    } catch (...) {
        return;
    }
    fail(file, line, std::string("expected exception: ") + expression);
}

inline int report(const char* name)
{
    std::cout << name << ": " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}

} // namespace search_test

#define CHECK(expression)                                                                          \
    ::search_test::check_true(__FILE__, __LINE__, #expression, static_cast<bool>(expression))
#define CHECK_FALSE(expression)                                                                    \
    ::search_test::check_false(__FILE__, __LINE__, #expression, static_cast<bool>(expression))
#define CHECK_EQ(left, right)                                                                      \
    ::search_test::check_equal(__FILE__, __LINE__, #left, #right, left, right)
#define CHECK_THROWS(expression)                                                                   \
    ::search_test::check_throws(__FILE__, __LINE__, #expression, [&] { expression; })
