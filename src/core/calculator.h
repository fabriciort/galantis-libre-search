// Safe arithmetic evaluator and unit/number converter.
// The Python version parsed expressions
// with ast.parse; this one has a small recursive-descent parser for the same
// expression subset, with Python's precedence, literals and float semantics.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

struct CalcResult {
    std::string kind; // "calculation" | "conversion"
    std::string expression;
    std::string formatted_value;
    std::string raw_value;
    std::string subtitle;
    std::vector<std::string> extra_lines;
};

// Nullopt when the text is not arithmetic. Throws ValueError where the Python
// function raised (for example "1.2.3% of 5", which used to abort the search
// and is deliberately preserved).
std::optional<CalcResult> evaluate_math(std::string_view query);

std::optional<CalcResult> evaluate_conversion(std::string_view query);

} // namespace search_core
