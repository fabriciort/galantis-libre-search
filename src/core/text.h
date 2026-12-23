// Text helpers that reproduce the Python string semantics the original
// implementation relied on: Unicode-aware lower/casefold, code-point
// indexing and slicing, str.strip()/split() whitespace, and number
// formatting (f"{v:g}", f"{v:.8f}", f"{n:,}", round()).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

// Decodes UTF-8. Invalid bytes become U+FFFD when `replace` is set and are
// dropped otherwise (Python's errors="replace" / errors="ignore").
std::string utf8_sanitize(std::string_view text, bool replace);
std::u32string to_utf32(std::string_view text);
std::string to_utf8(std::u32string_view text);

// Python str.isspace() for the characters that occur in practice.
bool is_space(char32_t c);
bool is_space(std::string_view text); // any whitespace character
bool is_alpha_ascii(std::string_view text);

// Lower-cases Latin-1, Latin Extended-A, Greek and Cyrillic letters; other
// characters are kept. `casefold` also maps the common ligatures.
std::string lower(std::string_view text);
std::string casefold(std::string_view text);

std::string strip(std::string_view text);
std::vector<std::string> split_ws(std::string_view text);
std::string join(const std::vector<std::string>& parts, std::string_view separator);
// str.split(sep): keeps empty fields.
std::vector<std::string> split(std::string_view text, std::string_view separator);
std::string replace_all(std::string_view text, std::string_view from, std::string_view to);
// Python str.splitlines().
std::vector<std::string> splitlines(std::string_view text);

bool starts_with(std::string_view text, std::string_view prefix);
bool ends_with(std::string_view text, std::string_view suffix);

// Code-point helpers.
size_t cp_length(std::string_view text);
// text[start:start + count]; a negative `count` means "to the end".
std::string cp_slice(std::string_view text, size_t start, ptrdiff_t count = -1);
// Code-point index of the first occurrence of `needle`, or npos.
size_t cp_find(std::string_view text, std::string_view needle, size_t start_cp = 0);

// Python round(float) with no digits: half to even, as an integral double.
double python_round(double value);
// f"{value:.{digits}f}" followed by .rstrip("0").rstrip(".") when `strip_zeros`.
std::string format_fixed(double value, int digits, bool strip_zeros = true);
// f"{value:g}" with the default precision of 6 significant digits.
std::string format_general(double value);
// Groups the digits of an integer with `group` (f"{n:,}" then a replace).
std::string format_thousands(long long value, std::string_view group = " ");
// Reads a decimal integer written with '.' or ',' as the decimal mark.
std::optional<double> parse_number(std::string_view text);
// Reads a Python float literal the way float() does; nullopt on error.
std::optional<double> parse_float(std::string_view text);

} // namespace search_core
