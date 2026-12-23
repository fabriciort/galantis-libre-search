#include "calculator.h"

#include "errors.h"
#include "i18n.h"
#include "text.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <map>
#include <numbers>

namespace search_core {
namespace {

// The calculator needs 128-bit integers to match Python's arbitrary-precision
// integer literals and bitwise operations. __extension__ keeps -Wpedantic quiet.
__extension__ typedef __int128 int128_t;
__extension__ typedef unsigned __int128 uint128_t;

// ---------------------------------------------------------------- literals --

struct ParseError {
};

bool digit(char c)
{
    return c >= '0' && c <= '9';
}

bool is_word(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || digit(c) || c == '_';
}

std::optional<unsigned> digit_value(char c)
{
    if (c >= '0' && c <= '9')
        return static_cast<unsigned>(c - '0');
    if (c >= 'a' && c <= 'f')
        return static_cast<unsigned>(c - 'a' + 10);
    if (c >= 'A' && c <= 'F')
        return static_cast<unsigned>(c - 'A' + 10);
    return std::nullopt;
}

// Reads digits separated by single underscores, as Python's numeric literals
// allow. Returns the cleaned digits and leaves the cursor past them.
std::string read_digits(std::string_view text, size_t& pos, int base)
{
    std::string digits;
    bool previous_underscore = false;
    bool any = false;
    while (pos < text.size()) {
        const char c = text[pos];
        if (c == '_') {
            if (!any || previous_underscore)
                throw ParseError{};
            previous_underscore = true;
            ++pos;
            continue;
        }
        const auto value = digit_value(c);
        if (!value || *value >= static_cast<unsigned>(base))
            break;
        digits += c;
        previous_underscore = false;
        any = true;
        ++pos;
    }
    if (!any || previous_underscore)
        throw ParseError{};
    return digits;
}

// Converts an integer literal to a double: Python converts the exact integer
// and raises OverflowError past the double range, which ends up as nullopt.
double decimal_to_double(std::string_view digits)
{
    // Fast path: exact accumulation while it fits in 128 bits.
    uint128_t magnitude = 0;
    bool fits = true;
    for (const char c : digits) {
        const unsigned digit = static_cast<unsigned>(c - '0');
        if (magnitude > (std::numeric_limits<uint128_t>::max() - digit) / 10) {
            fits = false;
            break;
        }
        magnitude = magnitude * 10 + digit;
    }
    if (fits)
        return static_cast<double>(magnitude);
    // Longer literals: strtod rounds the decimal text to the nearest double,
    // which is what float(int(text)) produces as well.
    const std::string copy(digits);
    return std::strtod(copy.c_str(), nullptr);
}

double based_to_double(std::string_view digits, int base)
{
    uint128_t magnitude = 0;
    bool fits = true;
    for (const char c : digits) {
        const unsigned digit = *digit_value(c);
        if (magnitude > (std::numeric_limits<uint128_t>::max() - digit) / static_cast<unsigned>(base)) {
            fits = false;
            break;
        }
        magnitude = magnitude * static_cast<unsigned>(base) + digit;
    }
    if (!fits) {
        long double value = 0;
        for (const char c : digits)
            value = value * base + static_cast<long double>(*digit_value(c));
        return static_cast<double>(value);
    }
    return static_cast<double>(magnitude);
}

// Python's round(value, ndigits) for the values the calculator produces.
double round_to(double value, double digits_value)
{
    if (!std::isfinite(value) || value == 0)
        return value;
    if (!std::isfinite(digits_value))
        throw ValueError("Non-finite result");
    if (digits_value > 21)
        return value;
    if (digits_value < -4000)
        return 0.0;
    const auto digits = static_cast<int64_t>(digits_value);
    if (digits >= 0) {
        const std::string formatted = format_fixed(value, static_cast<int>(digits), false);
        return std::strtod(formatted.c_str(), nullptr);
    }
    const long double factor = std::pow(10.0L, static_cast<long double>(-digits));
    return static_cast<double>(python_round(static_cast<double>(value / factor)) * static_cast<double>(factor));
}

// ---------------------------------------------------------------- parser ----

class ExpressionParser
{
public:
    explicit ExpressionParser(std::string_view text)
        : m_text(text)
    {
    }

    double parse()
    {
        const double value = expression();
        skip_space();
        if (m_pos != m_text.size())
            throw ParseError{};
        return value;
    }

private:
    std::string_view m_text;
    size_t m_pos = 0;

    void skip_space()
    {
        while (m_pos < m_text.size() && is_space(m_text[m_pos]))
            ++m_pos;
    }

    bool eat(std::string_view token)
    {
        skip_space();
        if (m_text.substr(m_pos).starts_with(token)) {
            m_pos += token.size();
            return true;
        }
        return false;
    }

    [[noreturn]] void fail() { throw ParseError{}; }

    // Python's bitwise operators sit between comparisons and arithmetic; `^`
    // never reaches them because the caret is rewritten to `**` first.
    double expression()
    {
        return bit_or();
    }

    double bit_or()
    {
        double value = bit_and();
        for (;;) {
            skip_space();
            if (m_pos < m_text.size() && m_text[m_pos] == '|') {
                ++m_pos;
                value = static_cast<double>(int128_of(value) | int128_of(bit_and()));
            } else {
                return value;
            }
        }
    }

    double bit_and()
    {
        double value = shift();
        for (;;) {
            skip_space();
            if (m_pos < m_text.size() && m_text[m_pos] == '&') {
                ++m_pos;
                value = static_cast<double>(int128_of(value) & int128_of(shift()));
            } else {
                return value;
            }
        }
    }

    double shift()
    {
        double value = additive();
        for (;;) {
            skip_space();
            if (m_text.substr(m_pos).starts_with("<<")) {
                m_pos += 2;
                const int128_t count = int128_of(additive());
                if (count < 0)
                    throw ValueError("negative shift count");
                const long double shifted = std::ldexp(static_cast<long double>(int128_of(value)), static_cast<int>(std::min<int128_t>(count, 100000)));
                value = static_cast<double>(shifted);
            } else if (m_text.substr(m_pos).starts_with(">>")) {
                m_pos += 2;
                const int128_t count = int128_of(additive());
                if (count < 0)
                    throw ValueError("negative shift count");
                value = static_cast<double>(int128_of(value) >> static_cast<int>(std::min<int128_t>(count, 100000)));
            } else {
                return value;
            }
        }
    }

    // additive := term (('+' | '-') term)*
    double additive()
    {
        double value = term();
        for (;;) {
            skip_space();
            if (m_pos >= m_text.size())
                return value;
            const char c = m_text[m_pos];
            if (c == '+') {
                ++m_pos;
                value += term();
            } else if (c == '-') {
                ++m_pos;
                value -= term();
            } else {
                return value;
            }
        }
    }

    // term := factor (('*' | '/' | '//' | '%') factor)*
    double term()
    {
        double value = factor();
        for (;;) {
            skip_space();
            if (m_pos >= m_text.size())
                return value;
            if (m_text.substr(m_pos).starts_with("//")) {
                m_pos += 2;
                value = floor_div(value, factor());
            } else if (m_text[m_pos] == '*') {
                ++m_pos;
                value *= factor();
            } else if (m_text[m_pos] == '/') {
                ++m_pos;
                const double divisor = factor();
                if (divisor == 0.0)
                    throw ParseError{}; // ZeroDivisionError
                value /= divisor;
            } else if (m_text[m_pos] == '%') {
                ++m_pos;
                value = modulo(value, factor());
            } else {
                return value;
            }
        }
    }

    // factor := ('+' | '-') factor | power
    double factor()
    {
        skip_space();
        if (m_pos < m_text.size()) {
            if (m_text[m_pos] == '+') {
                ++m_pos;
                return factor();
            }
            if (m_text[m_pos] == '-') {
                ++m_pos;
                return -factor();
            }
        }
        return power();
    }

    // power := atom ('**' factor)?
    double power()
    {
        const double base = atom();
        skip_space();
        if (m_text.substr(m_pos).starts_with("**")) {
            m_pos += 2;
            const double exponent = factor();
            if (std::abs(exponent) > 1000)
                throw ValueError("Exponent too large");
            return std::pow(base, exponent);
        }
        return base;
    }

    double atom()
    {
        skip_space();
        if (m_pos >= m_text.size())
            fail();
        const char c = m_text[m_pos];
        if (c == '(') {
            ++m_pos;
            const double value = expression();
            skip_space();
            if (m_pos >= m_text.size() || m_text[m_pos] != ')')
                fail();
            ++m_pos;
            return value;
        }
        if (digit(c) || (c == '.' && m_pos + 1 < m_text.size() && digit(m_text[m_pos + 1])))
            return number();
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_')
            return identifier();
        fail();
    }

    double number()
    {
        // Base-prefixed integers, as Python writes them.
        if (m_text[m_pos] == '0' && m_pos + 1 < m_text.size()) {
            const char marker = m_text[m_pos + 1];
            const int base = marker == 'x' || marker == 'X' ? 16
                : marker == 'b' || marker == 'B'                ? 2
                : marker == 'o' || marker == 'O'                ? 8
                                                                : 0;
            if (base) {
                m_pos += 2;
                return based_to_double(read_digits(m_text, m_pos, base), base);
            }
        }
        const size_t start = m_pos;
        bool leading_zero = m_text[m_pos] == '0';
        bool is_float = m_text[m_pos] == '.';
        std::string digits = is_float ? std::string() : read_digits(m_text, m_pos, 10);
        if (m_pos < m_text.size() && m_text[m_pos] == '.') {
            is_float = true;
            ++m_pos;
            // A trailing dot is valid: 1. == 1.0
            if (m_pos < m_text.size() && digit(m_text[m_pos]))
                digits += read_digits(m_text, m_pos, 10);
        }
        if (m_pos < m_text.size() && (m_text[m_pos] == 'e' || m_text[m_pos] == 'E')) {
            is_float = true;
            ++m_pos;
            if (m_pos < m_text.size() && (m_text[m_pos] == '+' || m_text[m_pos] == '-'))
                ++m_pos;
            if (m_pos >= m_text.size() || !digit(m_text[m_pos]))
                fail();
            digits += 'e';
            digits += read_digits(m_text, m_pos, 10);
        }
        if (!is_float) {
            // Python 3 rejects decimal literals with a nonzero leading digit
            // after a zero, but accepts 0, 00 and 000.
            if (leading_zero && digits.size() > 1 && digits.find_first_not_of('0') != std::string::npos)
                fail();
            return decimal_to_double(digits);
        }
        std::string text(m_text.substr(start, m_pos - start));
        text.erase(std::remove(text.begin(), text.end(), '_'), text.end());
        char* end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        if (end != text.c_str() + text.size())
            fail();
        return value;
    }

    double identifier()
    {
        const size_t start = m_pos;
        while (m_pos < m_text.size()) {
            const char c = m_text[m_pos];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || digit(c) || c == '_')
                ++m_pos;
            else
                break;
        }
        const std::string name = lower(m_text.substr(start, m_pos - start));

        skip_space();
        if (m_pos < m_text.size() && m_text[m_pos] == '(')
            return call(name);

        if (name == "pi")
            return std::numbers::pi;
        if (name == "e")
            return std::numbers::e;
        if (name == "tau")
            return 2.0 * std::numbers::pi;
        throw ValueError("Unknown symbol: " + name);
    }

    double call(const std::string& name)
    {
        ++m_pos; // '('
        std::vector<double> args;
        skip_space();
        if (m_pos < m_text.size() && m_text[m_pos] == ')') {
            ++m_pos;
        } else {
            for (;;) {
                args.push_back(expression());
                skip_space();
                if (m_pos >= m_text.size())
                    fail();
                if (m_text[m_pos] == ',') {
                    ++m_pos;
                    continue;
                }
                if (m_text[m_pos] == ')') {
                    ++m_pos;
                    break;
                }
                fail();
            }
        }
        return invoke(name, args);
    }

    static double single(const std::vector<double>& args)
    {
        if (args.size() != 1)
            throw ValueError("Unsupported expression");
        return args[0];
    }

    static int128_t int128_of(double value)
    {
        if (!std::isfinite(value) || std::abs(value) >= 1.7e38)
            throw ValueError("Integer out of range");
        return static_cast<int128_t>(std::trunc(value));
    }

    static double invoke(const std::string& name, const std::vector<double>& args)
    {
        if (name == "sqrt") return std::sqrt(single(args));
        if (name == "abs") return std::fabs(single(args));
        if (name == "sin") return std::sin(single(args));
        if (name == "cos") return std::cos(single(args));
        if (name == "tan") return std::tan(single(args));
        if (name == "asin") return std::asin(single(args));
        if (name == "acos") return std::acos(single(args));
        if (name == "atan") return std::atan(single(args));
        if (name == "log") return std::log10(single(args));
        if (name == "ln") return std::log(single(args));
        if (name == "log2") return std::log2(single(args));
        if (name == "exp") return std::exp(single(args));
        if (name == "deg") return single(args) * 180.0 / std::numbers::pi;
        if (name == "rad") return single(args) * std::numbers::pi / 180.0;
        if (name == "pow") {
            if (args.size() != 2)
                throw ValueError("Unsupported expression");
            return std::pow(args[0], args[1]);
        }
        if (name == "floor") {
            const double value = single(args);
            if (!std::isfinite(value))
                throw ValueError("Non-finite result");
            return std::floor(value);
        }
        if (name == "ceil") {
            const double value = single(args);
            if (!std::isfinite(value))
                throw ValueError("Non-finite result");
            return std::ceil(value);
        }
        if (name == "round") {
            if (args.empty() || args.size() > 2)
                throw ValueError("Unsupported expression");
            if (args.size() == 1) {
                if (!std::isfinite(args[0]))
                    throw ValueError("Non-finite result");
                return python_round(args[0]);
            }
            return round_to(args[0], args[1]);
        }
        if (name == "min" || name == "max") {
            if (args.size() < 2)
                throw ValueError("Unsupported expression");
            double value = args[0];
            for (size_t i = 1; i < args.size(); ++i)
                value = name == "min" ? std::min(value, args[i]) : std::max(value, args[i]);
            return value;
        }
        if (name == "fact") {
            const double argument = single(args);
            if (!std::isfinite(argument))
                throw ValueError("Non-finite result");
            const int128_t value = int128_of(argument);
            if (value < 0)
                throw ValueError("factorial() not defined for negative values");
            // float(math.factorial(n)) overflows for n > 170, and Python then
            // raises OverflowError; infinity here reaches the same nullopt.
            if (value > 1000)
                return std::numeric_limits<double>::infinity();
            double result = 1;
            for (int64_t i = 2; i <= static_cast<int64_t>(value); ++i)
                result *= static_cast<double>(i);
            return result;
        }
        throw ValueError("Unknown function: " + name);
    }

    // CPython's float_divmod, which // and % share.
    static void float_divmod(double left, double right, double& floor_div, double& mod)
    {
        if (right == 0.0)
            throw ParseError{};
        mod = std::fmod(left, right);
        double div = (left - mod) / right;
        if (mod != 0) {
            if ((right < 0) != (mod < 0)) {
                mod += right;
                div -= 1.0;
            }
        } else {
            mod = std::copysign(0.0, right);
        }
        floor_div = std::floor(div);
        if (div - floor_div > 0.5)
            floor_div += 1.0;
    }

    static double floor_div(double left, double right)
    {
        double quotient = 0;
        double mod = 0;
        float_divmod(left, right, quotient, mod);
        return quotient;
    }

    static double modulo(double left, double right)
    {
        double quotient = 0;
        double mod = 0;
        float_divmod(left, right, quotient, mod);
        return mod;
    }
};

// ------------------------------------------------------------- formatting ---

std::string integer_text(double value)
{
    if (value == 0)
        return "0";
    if (std::abs(value) < 9.2e18)
        return std::to_string(static_cast<long long>(value));
    return format_fixed(value, 0, false); // printf prints the exact integer
}

// Python's repr(float), used for round(val, 8) results.
std::string python_float_repr(double value)
{
    if (std::isnan(value))
        return "nan";
    if (std::isinf(value))
        return value < 0 ? "-inf" : "inf";
    if (value == 0)
        return std::signbit(value) ? "-0.0" : "0.0";
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, value);
    std::string text(buffer, result.ptr);
    if (text.find('.') == std::string::npos && text.find('e') == std::string::npos
        && text.find('E') == std::string::npos)
        text += ".0";
    return text;
}

// 1,234 or 12,345,678: one to three digits, and then groups of three.
bool grouped_by_comma(std::string_view token)
{
    const size_t first = token.find(',');
    if (first == std::string_view::npos || first == 0 || first > 3 || (token.size() - first) % 4 != 0)
        return false;
    for (size_t at = first; at < token.size(); ++at) {
        if ((token[at] == ',') != ((at - first) % 4 == 0))
            return false;
    }
    return true;
}

// Whole values below 1e15 without decimals, everything else with up to eight,
// written in the language in use.
std::string format_number(double value)
{
    if (std::isnan(value) || std::isinf(value))
        throw ValueError("Non-finite result");
    if (std::abs(value - python_round(value)) < 1e-10 && std::abs(value) < 1e15)
        return format_integer(static_cast<int64_t>(python_round(value)));
    return format_decimal(value, 8);
}

// Up to six significant digits, as typed: 0.5, 1234.5.
std::string format_typed(double value)
{
    const std::string plain = format_general(value);
    if (plain.find('e') != std::string::npos)
        return plain;
    const size_t point = plain.find('.');
    return format_decimal(value, point == std::string::npos ? 0 : static_cast<int>(plain.size() - point - 1));
}

// Writes the numbers of an expression with a decimal point and no groups. With
// both marks, the last is the decimal one: 1.234,5 and 1,234.5 are the same.
// Alone, a comma is decimal, except where it groups thousands: 1,234 is a
// thousand in English and one and a bit in Portuguese.
std::string plain_numbers(std::string_view text)
{
    std::string out;
    for (size_t at = 0; at < text.size();) {
        if (text[at] < '0' || text[at] > '9') {
            out += text[at] == ',' ? '.' : text[at];
            ++at;
            continue;
        }
        size_t end = at;
        while (end < text.size() && ((text[end] >= '0' && text[end] <= '9') || text[end] == '.' || text[end] == ','))
            ++end;
        const std::string_view token = text.substr(at, end - at);
        at = end;
        const size_t comma = token.rfind(',');
        const size_t point = token.rfind('.');
        char decimal = comma != std::string_view::npos ? ',' : '.';
        if (comma != std::string_view::npos && point != std::string_view::npos)
            decimal = comma > point ? ',' : '.';
        else if (grouped_by_comma(token) && ui_locale().groupSeparator() == ",")
            decimal = '.';
        for (const char c : token) {
            if (c == decimal)
                out += '.';
            else if (c != ',' && c != '.')
                out += c;
        }
    }
    return out;
}

std::string hex_bin_line(long long number)
{
    const bool negative = number < 0;
    const unsigned long long magnitude = negative
        ? 0ULL - static_cast<unsigned long long>(number)
        : static_cast<unsigned long long>(number);
    char hex[32];
    std::snprintf(hex, sizeof hex, "%llx", magnitude);
    std::string binary;
    if (magnitude == 0) {
        binary = "0";
    } else {
        int top = 63;
        while (top > 0 && ((magnitude >> top) & 1ULL) == 0)
            --top;
        for (int bit = top; bit >= 0; --bit)
            binary += ((magnitude >> bit) & 1ULL) ? '1' : '0';
    }
    return std::string("Hex: ") + (negative ? "-0x" : "0x") + hex
        + "   |   Bin: " + (negative ? "-0b" : "0b") + binary;
}

bool contains_operator_or_name(std::string_view expression)
{
    for (size_t i = 0; i < expression.size(); ++i) {
        const char c = expression[i];
        if (c == '+' || c == '-' || c == '*' || c == '/' || c == '(' || c == ')')
            return true;
        if (c == '0' && i + 2 < expression.size()) {
            if ((expression[i + 1] == 'x' || expression[i + 1] == 'X') && std::isxdigit(static_cast<unsigned char>(expression[i + 2])))
                return true;
            if ((expression[i + 1] == 'b' || expression[i + 1] == 'B') && (expression[i + 2] == '0' || expression[i + 2] == '1'))
                return true;
        }
        if (c == '0' && i + 1 < expression.size()) {
            if ((expression[i + 1] == 'x' || expression[i + 1] == 'X' || expression[i + 1] == 'b' || expression[i + 1] == 'B')
                && i + 2 >= expression.size())
                continue;
        }
    }
    // \b(sqrt|sin|cos|tan|log|ln|pi|abs|fact)\b, case-insensitively.
    static constexpr std::string_view names[] = {"sqrt", "sin", "cos", "tan", "log", "ln", "pi", "abs", "fact"};
    const std::string lowered = lower(expression);
    for (const std::string_view name : names) {
        size_t at = lowered.find(name);
        while (at != std::string::npos) {
            const bool left_boundary = at == 0 || !is_word(lowered[at - 1]);
            const size_t end = at + name.size();
            const bool right_boundary = end >= lowered.size() || !is_word(lowered[end]);
            if (left_boundary && right_boundary)
                return true;
            at = lowered.find(name, at + 1);
        }
    }
    return false;
}

bool only_digits_dots_space(std::string_view expression)
{
    for (const char c : expression) {
        if (!digit(c) && c != '.' && !is_space(c))
            return false;
    }
    return true;
}

// [\d.]+  (the percentage operands; "1.2.3" is accepted here and then fails
// in float(), exactly like the Python regular expression).
bool percent_operand(std::string_view text, size_t& pos, std::string& out)
{
    const size_t start = pos;
    while (pos < text.size() && (digit(text[pos]) || text[pos] == '.'))
        ++pos;
    out = std::string(text.substr(start, pos - start));
    return pos > start;
}

// ([a-zA-Z°/]+) in UTF-8: ° is C2 B0.
void skip_unit(std::string_view text, size_t& pos)
{
    while (pos < text.size()) {
        const char c = text[pos];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '/' || c == '\xC2' || c == '\xB0') {
            ++pos;
            continue;
        }
        break;
    }
}

bool is_temperature(const std::map<std::string, std::string, std::less<>>& aliases, const std::string& unit)
{
    return aliases.contains(unit);
}

std::string conversion_title(std::string_view category)
{
    if (category == "length") return tr("Length conversion");
    if (category == "mass") return tr("Mass conversion");
    if (category == "data") return tr("Data conversion");
    if (category == "speed") return tr("Speed conversion");
    if (category == "time") return tr("Time conversion");
    return tr("Volume conversion");
}

struct LinearUnit {
    std::string category;
    double factor;
    std::string label;
};

const std::map<std::string, LinearUnit, std::less<>>& linear_units()
{
    static const std::map<std::string, LinearUnit, std::less<>> units = {
        {"mm", {"length", 0.001, "mm"}}, {"millimeter", {"length", 0.001, "mm"}},
        {"millimeters", {"length", 0.001, "mm"}}, {"cm", {"length", 0.01, "cm"}},
        {"centimeter", {"length", 0.01, "cm"}}, {"centimeters", {"length", 0.01, "cm"}},
        {"m", {"length", 1.0, "m"}}, {"meter", {"length", 1.0, "m"}},
        {"meters", {"length", 1.0, "m"}}, {"metro", {"length", 1.0, "m"}},
        {"metros", {"length", 1.0, "m"}}, {"km", {"length", 1000.0, "km"}},
        {"kilometer", {"length", 1000.0, "km"}}, {"kilometers", {"length", 1000.0, "km"}},
        {"in", {"length", 0.0254, "in"}}, {"inch", {"length", 0.0254, "in"}},
        {"inches", {"length", 0.0254, "in"}}, {"pol", {"length", 0.0254, "in"}},
        {"ft", {"length", 0.3048, "ft"}}, {"foot", {"length", 0.3048, "ft"}},
        {"feet", {"length", 0.3048, "ft"}}, {"yd", {"length", 0.9144, "yd"}},
        {"yard", {"length", 0.9144, "yd"}}, {"yards", {"length", 0.9144, "yd"}},
        {"mi", {"length", 1609.344, "mi"}}, {"mile", {"length", 1609.344, "mi"}},
        {"kilometre", {"length", 1000.0, "km"}}, {"quilometro", {"length", 1000.0, "km"}},
        {"quilometros", {"length", 1000.0, "km"}}, {"centimetro", {"length", 0.01, "cm"}},
        {"centimetros", {"length", 0.01, "cm"}}, {"milimetro", {"length", 0.001, "mm"}},
        {"milimetros", {"length", 0.001, "mm"}}, {"polegada", {"length", 0.0254, "in"}},
        {"polegadas", {"length", 0.0254, "in"}}, {"jarda", {"length", 0.9144, "yd"}},
        {"jardas", {"length", 0.9144, "yd"}},
        {"miles", {"length", 1609.344, "mi"}}, {"milha", {"length", 1609.344, "mi"}},
        {"milhas", {"length", 1609.344, "mi"}},
        {"mg", {"mass", 1e-6, "mg"}}, {"g", {"mass", 0.001, "g"}},
        {"gram", {"mass", 0.001, "g"}},
        {"grama", {"mass", 0.001, "g"}}, {"gramas", {"mass", 0.001, "g"}},
        {"quilo", {"mass", 1.0, "kg"}}, {"quilos", {"mass", 1.0, "kg"}},
        {"quilograma", {"mass", 1.0, "kg"}}, {"quilogramas", {"mass", 1.0, "kg"}},
        {"libra", {"mass", 0.45359237, "lb"}}, {"libras", {"mass", 0.45359237, "lb"}},
        {"tonelada", {"mass", 1000.0, "t"}}, {"toneladas", {"mass", 1000.0, "t"}},
        {"grams", {"mass", 0.001, "g"}},
        {"kg", {"mass", 1.0, "kg"}}, {"kilogram", {"mass", 1.0, "kg"}},
        {"kilograms", {"mass", 1.0, "kg"}}, {"lb", {"mass", 0.45359237, "lb"}},
        {"lbs", {"mass", 0.45359237, "lb"}}, {"pound", {"mass", 0.45359237, "lb"}},
        {"pounds", {"mass", 0.45359237, "lb"}}, {"oz", {"mass", 0.028349523125, "oz"}},
        {"ton", {"mass", 1000.0, "t"}}, {"t", {"mass", 1000.0, "t"}},
        {"b", {"data", 1.0, "B"}}, {"byte", {"data", 1.0, "B"}},
        {"bytes", {"data", 1.0, "B"}}, {"kb", {"data", 1024.0, "KB"}},
        {"kib", {"data", 1024.0, "KiB"}}, {"mb", {"data", 1024.0 * 1024.0, "MB"}},
        {"mib", {"data", 1024.0 * 1024.0, "MiB"}}, {"gb", {"data", 1024.0 * 1024.0 * 1024.0, "GB"}},
        {"gib", {"data", 1024.0 * 1024.0 * 1024.0, "GiB"}},
        {"tb", {"data", 1024.0 * 1024.0 * 1024.0 * 1024.0, "TB"}},
        {"tib", {"data", 1024.0 * 1024.0 * 1024.0 * 1024.0, "TiB"}},
        {"m/s", {"speed", 1.0, "m/s"}}, {"km/h", {"speed", 1000.0 / 3600.0, "km/h"}},
        {"kmh", {"speed", 1000.0 / 3600.0, "km/h"}}, {"mph", {"speed", 1609.344 / 3600.0, "mph"}},
        {"knots", {"speed", 1852.0 / 3600.0, "kn"}}, {"kn", {"speed", 1852.0 / 3600.0, "kn"}},
        {"ms", {"time", 0.001, "ms"}}, {"s", {"time", 1.0, "s"}},
        {"sec", {"time", 1.0, "s"}}, {"second", {"time", 1.0, "s"}},
        {"segundo", {"time", 1.0, "s"}}, {"segundos", {"time", 1.0, "s"}},
        {"minuto", {"time", 60.0, "min"}}, {"minutos", {"time", 60.0, "min"}},
        {"seconds", {"time", 1.0, "s"}}, {"min", {"time", 60.0, "min"}},
        {"minute", {"time", 60.0, "min"}}, {"minutes", {"time", 60.0, "min"}},
        {"h", {"time", 3600.0, "h"}}, {"hr", {"time", 3600.0, "h"}},
        {"hour", {"time", 3600.0, "h"}}, {"hours", {"time", 3600.0, "h"}},
        {"hora", {"time", 3600.0, "h"}}, {"horas", {"time", 3600.0, "h"}},
        {"d", {"time", 86400.0, "d"}}, {"day", {"time", 86400.0, "d"}},
        {"days", {"time", 86400.0, "d"}}, {"dia", {"time", 86400.0, "d"}},
        {"dias", {"time", 86400.0, "d"}},
        {"ml", {"volume", 0.001, "mL"}}, {"l", {"volume", 1.0, "L"}},
        {"liter", {"volume", 1.0, "L"}}, {"liters", {"volume", 1.0, "L"}},
        {"litro", {"volume", 1.0, "L"}}, {"litros", {"volume", 1.0, "L"}},
        {"gal", {"volume", 3.785411784, "gal"}}, {"gallon", {"volume", 3.785411784, "gal"}},
        {"cup", {"volume", 0.2365882365, "cup"}},
    };
    return units;
}

const std::map<std::string, std::string, std::less<>>& temperature_aliases()
{
    static const std::map<std::string, std::string, std::less<>> aliases = {
        {"c", "C"}, {"°c", "C"}, {"celsius", "C"},
        {"f", "F"}, {"°f", "F"}, {"fahrenheit", "F"},
        {"k", "K"}, {"kelvin", "K"},
    };
    return aliases;
}

double convert_temperature(double value, const std::string& source, const std::string& destination)
{
    double celsius = 0;
    if (source == "C")
        celsius = value;
    else if (source == "F")
        celsius = (value - 32.0) * 5.0 / 9.0;
    else
        celsius = value - 273.15;
    if (destination == "C")
        return celsius;
    if (destination == "F")
        return celsius * 9.0 / 5.0 + 32.0;
    return celsius + 273.15;
}

} // namespace

std::optional<CalcResult> evaluate_math(std::string_view query)
{
    const std::string raw = strip(query);
    if (raw.empty())
        return std::nullopt;

    std::string normalized(raw);
    for (size_t at = normalized.find("×"); at != std::string::npos; at = normalized.find("×", at))
        normalized.replace(at, std::string("×").size(), "*");
    for (size_t at = normalized.find("÷"); at != std::string::npos; at = normalized.find("÷", at))
        normalized.replace(at, std::string("÷").size(), "/");
    normalized = plain_numbers(normalized);

    // Percentage shorthand: "15% de 200".
    {
        size_t pos = 0;
        std::string left;
        std::string right;
        if (percent_operand(normalized, pos, left)) {
            while (pos < normalized.size() && is_space(normalized[pos]))
                ++pos;
            if (pos < normalized.size() && normalized[pos] == '%') {
                ++pos;
                while (pos < normalized.size() && is_space(normalized[pos]))
                    ++pos;
                const bool has_keyword = pos + 2 <= normalized.size()
                    && lower(normalized.substr(pos, 2)) == "of";
                const bool has_de = !has_keyword && pos + 2 <= normalized.size()
                    && lower(normalized.substr(pos, 2)) == "de";
                if (has_keyword || has_de) {
                    pos += 2;
                    while (pos < normalized.size() && is_space(normalized[pos]))
                        ++pos;
                    const size_t right_start = pos;
                    std::string tail;
                    if (percent_operand(normalized, pos, tail) && pos == normalized.size()
                        && right_start < normalized.size()) {
                        right = tail;
                        // float() raises ValueError for "1.2.3", and that
                        // escaped the original search once; keep it.
                        const auto a_value = parse_float(left);
                        const auto b_value = parse_float(right);
                        if (!a_value || !b_value)
                            throw ValueError("could not convert string to float: '" + (!a_value ? left : right) + "'");
                        const double a = *a_value;
                        const double b = *b_value;
                        const double value = (a / 100.0) * b;
                        const std::string formatted = format_number(value);
                        CalcResult result;
                        result.kind = "calculation";
                        result.expression = raw;
                        result.formatted_value = formatted;
                        if (std::abs(value - python_round(value)) < 1e-10)
                            result.raw_value = integer_text(python_round(value));
                        else
                            result.raw_value = python_float_repr(round_to(value, 8));
                        result.subtitle = raw + " = " + formatted;
                        result.extra_lines = {format(tr("{percent}% of {value}"),
                                                     {{"percent", format_typed(a)}, {"value", format_typed(b)}}),
                                              tr("Press Enter to copy the result")};
                        return result;
                    }
                }
            }
        }
    }

    // Natural-math caret: `^` means exponentiation here, never bit xor.
    std::string expression = replace_all(normalized, "^", "**");
    if (!contains_operator_or_name(expression))
        return std::nullopt;
    if (only_digits_dots_space(expression))
        return std::nullopt;

    double value = 0;
    std::string formatted;
    try {
        value = ExpressionParser(expression).parse();
        formatted = format_number(value);
    } catch (const ParseError&) {
        return std::nullopt;
    } catch (const ValueError&) {
        return std::nullopt;
    } catch (const std::exception&) {
        return std::nullopt;
    }

    CalcResult result;
    result.kind = "calculation";
    result.expression = raw;
    result.formatted_value = formatted;
    const bool integral = std::abs(value - python_round(value)) < 1e-10;
    if (integral)
        result.raw_value = integer_text(python_round(value));
    else
        result.raw_value = format_fixed(value, 8);
    result.subtitle = raw + " = " + formatted;
    if (integral && std::abs(value) < 9007199254740992.0)
        result.extra_lines.push_back(hex_bin_line(static_cast<long long>(python_round(value))));
    result.extra_lines.push_back(tr("Enter to copy the result to the clipboard"));
    return result;
}

std::optional<CalcResult> evaluate_conversion(std::string_view query)
{
    std::string text(query);
    size_t pos = 0;
    while (pos < text.size() && is_space(text[pos]))
        ++pos;
    const size_t value_start = pos;
    if (pos < text.size() && text[pos] == '-')
        ++pos;
    if (pos >= text.size() || !digit(text[pos]))
        return std::nullopt;
    while (pos < text.size() && digit(text[pos]))
        ++pos;
    if (pos < text.size() && (text[pos] == '.' || text[pos] == ','))
        ++pos;
    while (pos < text.size() && digit(text[pos]))
        ++pos;
    if (pos == value_start)
        return std::nullopt;
    const std::string value_text = text.substr(value_start, pos - value_start);
    while (pos < text.size() && is_space(text[pos]))
        ++pos;
    const size_t unit_start = pos;
    skip_unit(text, pos);
    if (pos == unit_start)
        return std::nullopt;
    const std::string source_raw = lower(text.substr(unit_start, pos - unit_start));
    if (pos >= text.size() || !is_space(text[pos]))
        return std::nullopt;
    while (pos < text.size() && is_space(text[pos]))
        ++pos;
    static constexpr std::string_view keywords[] = {"para", "->", "to", "in", "em"};
    bool keyword = false;
    for (const std::string_view candidate : keywords) {
        if (text.substr(pos, candidate.size()) == candidate) {
            pos += candidate.size();
            keyword = true;
            break;
        }
    }
    if (!keyword)
        return std::nullopt;
    if (pos >= text.size() || !is_space(text[pos]))
        return std::nullopt;
    while (pos < text.size() && is_space(text[pos]))
        ++pos;
    const size_t destination_start = pos;
    skip_unit(text, pos);
    if (pos == destination_start)
        return std::nullopt;
    const std::string destination_raw = lower(text.substr(destination_start, pos - destination_start));
    while (pos < text.size() && is_space(text[pos]))
        ++pos;
    if (pos != text.size())
        return std::nullopt;

    const std::string number_text = plain_numbers(value_text);
    const auto parsed = parse_float(number_text);
    if (!parsed)
        return std::nullopt;
    const double value = *parsed;

    const auto& temperatures = temperature_aliases();
    if (is_temperature(temperatures, source_raw) && is_temperature(temperatures, destination_raw)) {
        const std::string source = temperatures.at(source_raw);
        const std::string destination = temperatures.at(destination_raw);
        const double converted = convert_temperature(value, source, destination);
        const std::string formatted = format_number(converted)
            + (destination == "C" || destination == "F" ? " °" + destination : " K");
        CalcResult result;
        result.kind = "conversion";
        result.expression = strip(query);
        result.formatted_value = formatted;
        result.raw_value = formatted;
        result.subtitle = format_typed(value) + " °" + source + " = " + formatted;
        result.extra_lines = {tr("Temperature conversion"), tr("Enter to copy the result")};
        return result;
    }

    const auto& units = linear_units();
    const auto source = units.find(source_raw);
    const auto destination = units.find(destination_raw);
    if (source != units.end() && destination != units.end()) {
        if (source->second.category != destination->second.category)
            return std::nullopt;
        const double converted = (value * source->second.factor) / destination->second.factor;
        const std::string formatted = format_number(converted) + " " + destination->second.label;
        CalcResult result;
        result.kind = "conversion";
        result.expression = strip(query);
        result.formatted_value = formatted;
        result.raw_value = formatted;
        result.subtitle = format_typed(value) + " " + source->second.label + " = " + formatted;
        result.extra_lines = {conversion_title(source->second.category),
                              tr("Enter to copy the result")};
        return result;
    }
    return std::nullopt;
}

} // namespace search_core
