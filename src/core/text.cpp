#include "text.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace search_core {
namespace {

// One Unicode code point, or a negative value for an invalid byte.
constexpr ptrdiff_t invalid_byte = -1;

struct Decoder {
    std::string_view text;
    size_t pos = 0;

    bool done() const { return pos >= text.size(); }

    ptrdiff_t next()
    {
        const auto first = static_cast<unsigned char>(text[pos++]);
        if (first < 0x80)
            return first;
        int length = 0;
        char32_t cp = 0;
        if ((first & 0xE0) == 0xC0) { length = 1; cp = first & 0x1F; }
        else if ((first & 0xF0) == 0xE0) { length = 2; cp = first & 0x0F; }
        else if ((first & 0xF8) == 0xF0) { length = 3; cp = first & 0x07; }
        else return invalid_byte;
        if (pos + length > text.size())
            return invalid_byte;
        for (int i = 0; i < length; ++i) {
            const auto byte = static_cast<unsigned char>(text[pos]);
            if ((byte & 0xC0) != 0x80)
                return invalid_byte;
            cp = (cp << 6) | (byte & 0x3F);
            ++pos;
        }
        const bool overlong = (length == 1 && cp < 0x80) || (length == 2 && cp < 0x800) || (length == 3 && cp < 0x10000);
        const bool surrogate = cp >= 0xD800 && cp <= 0xDFFF;
        if (overlong || surrogate || cp > 0x10FFFF)
            return invalid_byte;
        return static_cast<ptrdiff_t>(cp);
    }
};

char32_t lower_code_point(char32_t c, bool* expanded)
{
    if (c < 0xC0)
        return (c >= 'A' && c <= 'Z') ? c + 0x20 : c;
    // Latin-1 Supplement (0xD7 and 0xF7 are multiplication and division signs)
    if ((c >= 0xC0 && c <= 0xD6) || (c >= 0xD9 && c <= 0xDE))
        return c + 0x20;
    if (c == 0x130) { // Latin capital letter I with dot above
        *expanded = true;
        return 'i';
    }
    if (c <= 0xFF)
        return c;
    // Latin Extended-A
    if (c >= 0x100 && c <= 0x137 && c % 2 == 0)
        return c + 1;
    if (c >= 0x139 && c <= 0x148 && c % 2 == 1)
        return c + 1;
    if (c >= 0x14A && c <= 0x177 && c % 2 == 0)
        return c + 1;
    if (c == 0x178)
        return 0xFF;
    if (c >= 0x179 && c <= 0x17E && c % 2 == 1)
        return c + 1;
    // Greek and Cyrillic
    if (c >= 0x391 && c <= 0x3AB && c != 0x3A2)
        return c + 0x20;
    if (c >= 0x400 && c <= 0x40F)
        return c + 0x50;
    if (c >= 0x410 && c <= 0x44F)
        return c + 0x20;
    if (c == 0x1E9E) // capital sharp s
        return 0xDF;
    return c;
}

// Case folding of a single code point that lower() leaves alone.
const char* casefold_expansion(char32_t c)
{
    switch (c) {
    case 0xDF: return "ss"; // ß
    case 0x149: return "\xCA\xBCn"; // ŉ
    case 0xFB00: return "ff";
    case 0xFB01: return "fi";
    case 0xFB02: return "fl";
    case 0xFB03: return "ffi";
    case 0xFB04: return "ffl";
    case 0xFB05: return "st";
    case 0xFB06: return "st";
    default: return nullptr;
    }
}

std::string format(const char* pattern, double value)
{
    char buffer[512];
    const int written = std::snprintf(buffer, sizeof buffer, pattern, value);
    if (written < 0 || static_cast<size_t>(written) >= sizeof buffer)
        return {};
    return {buffer, static_cast<size_t>(written)};
}

} // namespace

namespace {

void append_utf8(std::string& out, char32_t c)
{
    out += to_utf8(std::u32string_view{&c, 1});
}

} // namespace

std::string utf8_sanitize(std::string_view text, bool replace)
{
    std::string out;
    out.reserve(text.size());
    Decoder decoder{text};
    while (!decoder.done()) {
        const ptrdiff_t cp = decoder.next();
        if (cp == invalid_byte) {
            if (replace)
                append_utf8(out, 0xFFFD);
            continue;
        }
        append_utf8(out, static_cast<char32_t>(cp));
    }
    return out;
}

std::u32string to_utf32(std::string_view text)
{
    std::u32string out;
    out.reserve(text.size());
    Decoder decoder{text};
    while (!decoder.done()) {
        const ptrdiff_t cp = decoder.next();
        out.push_back(cp == invalid_byte ? 0xFFFD : static_cast<char32_t>(cp));
    }
    return out;
}

std::string to_utf8(std::u32string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (const char32_t c : text) {
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

bool is_space(char32_t c)
{
    if (c == ' ' || (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x1F))
        return true;
    switch (c) {
    case 0x85: case 0xA0: case 0x1680: case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000:
        return true;
    default:
        return c >= 0x2000 && c <= 0x200A;
    }
}

bool is_space(std::string_view text)
{
    for (const char32_t c : to_utf32(text))
        if (is_space(c))
            return true;
    return false;
}

bool is_alpha_ascii(std::string_view text)
{
    if (text.empty())
        return false;
    for (const char c : text) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')))
            return false;
    }
    return true;
}

std::string lower(std::string_view text)
{
    std::u32string wide = to_utf32(text);
    std::string out;
    for (char32_t& c : wide) {
        bool expanded = false;
        const char32_t lowered = lower_code_point(c, &expanded);
        append_utf8(out, lowered);
        if (expanded)
            append_utf8(out, 0x307); // combining dot above
    }
    return out;
}

std::string casefold(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    Decoder decoder{text};
    while (!decoder.done()) {
        const ptrdiff_t cp = decoder.next();
        if (cp == invalid_byte) {
            out += "\xEF\xBF\xBD";
            continue;
        }
        bool expanded = false;
        const char32_t lowered = lower_code_point(static_cast<char32_t>(cp), &expanded);
        if (const char* expansion = casefold_expansion(lowered))
            out += expansion;
        else
            append_utf8(out, lowered);
        if (expanded)
            append_utf8(out, 0x307);
    }
    return out;
}

std::string strip(std::string_view text)
{
    const std::u32string wide = to_utf32(text);
    size_t begin = 0;
    size_t end = wide.size();
    while (begin < end && is_space(wide[begin]))
        ++begin;
    while (end > begin && is_space(wide[end - 1]))
        --end;
    return to_utf8(std::u32string_view{wide}.substr(begin, end - begin));
}

std::vector<std::string> split_ws(std::string_view text)
{
    std::vector<std::string> out;
    std::u32string current;
    for (const char32_t c : to_utf32(text)) {
        if (is_space(c)) {
            if (!current.empty()) {
                out.push_back(to_utf8(current));
                current.clear();
            }
        } else {
            current.push_back(c);
        }
    }
    if (!current.empty())
        out.push_back(to_utf8(current));
    return out;
}

std::string join(const std::vector<std::string>& parts, std::string_view separator)
{
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i)
            out += separator;
        out += parts[i];
    }
    return out;
}

std::vector<std::string> split(std::string_view text, std::string_view separator)
{
    std::vector<std::string> out;
    if (separator.empty()) {
        out.emplace_back(text);
        return out;
    }
    size_t begin = 0;
    for (;;) {
        const size_t at = text.find(separator, begin);
        if (at == std::string_view::npos) {
            out.emplace_back(text.substr(begin));
            return out;
        }
        out.emplace_back(text.substr(begin, at - begin));
        begin = at + separator.size();
    }
}

std::string replace_all(std::string_view text, std::string_view from, std::string_view to)
{
    if (from.empty())
        return std::string(text);
    std::string out;
    size_t begin = 0;
    for (;;) {
        const size_t at = text.find(from, begin);
        if (at == std::string_view::npos) {
            out += text.substr(begin);
            return out;
        }
        out += text.substr(begin, at - begin);
        out += to;
        begin = at + from.size();
    }
}

std::vector<std::string> splitlines(std::string_view text)
{
    std::vector<std::string> out;
    std::string current;
    Decoder decoder{text};
    while (!decoder.done()) {
        const size_t before = decoder.pos;
        const ptrdiff_t cp = decoder.next();
        const char32_t c = cp == invalid_byte ? 0xFFFD : static_cast<char32_t>(cp);
        if (c == '\r' || c == '\n') {
            if (c == '\r' && decoder.pos < text.size() && text[decoder.pos] == '\n')
                ++decoder.pos;
            out.push_back(std::exchange(current, {}));
            continue;
        }
        if (c == 0x0B || c == 0x0C || (c >= 0x1C && c <= 0x1E) || c == 0x85 || c == 0x2028 || c == 0x2029) {
            out.push_back(std::exchange(current, {}));
            continue;
        }
        current += text.substr(before, decoder.pos - before);
    }
    if (!current.empty())
        out.push_back(std::move(current));
    return out;
}

bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.compare(0, prefix.size(), prefix) == 0;
}

bool ends_with(std::string_view text, std::string_view suffix)
{
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

size_t cp_length(std::string_view text)
{
    size_t count = 0;
    Decoder decoder{text};
    while (!decoder.done()) {
        decoder.next();
        ++count;
    }
    return count;
}

std::string cp_slice(std::string_view text, size_t start, ptrdiff_t count)
{
    Decoder decoder{text};
    size_t index = 0;
    size_t begin = text.size();
    while (!decoder.done()) {
        const size_t at = decoder.pos;
        decoder.next();
        if (index == start)
            begin = at;
        if (count >= 0 && index == start + static_cast<size_t>(count))
            return std::string(text.substr(begin, at - begin));
        ++index;
    }
    if (begin == text.size())
        return {};
    return std::string(text.substr(begin));
}

size_t cp_find(std::string_view text, std::string_view needle, size_t start_cp)
{
    Decoder decoder{text};
    size_t index = 0;
    while (!decoder.done()) {
        const size_t at = decoder.pos;
        decoder.next();
        if (index >= start_cp && text.compare(at, needle.size(), needle) == 0)
            return index;
        ++index;
    }
    return std::string::npos;
}

double python_round(double value)
{
    if (!std::isfinite(value))
        return value;
    // The digits printf prints are correctly rounded and ties go to even.
    const std::string digits = format("%.0f", value);
    return std::strtod(digits.c_str(), nullptr);
}

std::string format_fixed(double value, int digits, bool strip_zeros)
{
    std::string out = format((std::string("%.") + std::to_string(digits) + "f").c_str(), value);
    if (strip_zeros && out.find('.') != std::string::npos) {
        while (!out.empty() && out.back() == '0')
            out.pop_back();
        if (!out.empty() && out.back() == '.')
            out.pop_back();
    }
    return out;
}

std::string format_general(double value)
{
    return format("%.6g", value);
}

std::string format_thousands(long long value, std::string_view group)
{
    std::string digits = std::to_string(value < 0 ? -value : value);
    std::string out;
    if (value < 0)
        out += '-';
    for (size_t i = 0; i < digits.size(); ++i) {
        if (i && (digits.size() - i) % 3 == 0)
            out += group;
        out += digits[i];
    }
    return out;
}

std::optional<double> parse_number(std::string_view text)
{
    std::string copy(text);
    for (char& c : copy)
        if (c == ',')
            c = '.';
    return parse_float(copy);
}

std::optional<double> parse_float(std::string_view text)
{
    const std::string copy = strip(text);
    if (copy.empty() || is_space(copy))
        return std::nullopt;
    char* end = nullptr;
    // Like Python, an overflow gives infinity and an underflow gives zero.
    const double value = std::strtod(copy.c_str(), &end);
    if (end != copy.c_str() + copy.size())
        return std::nullopt;
    return value;
}

} // namespace search_core
