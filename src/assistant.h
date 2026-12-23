#pragma once

#include "core/i18n.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>

namespace assistant {
inline bool question(std::string text)
{
    const auto last = text.find_last_not_of(" \t\n");
    if (last == std::string::npos) return false;
    text.resize(last + 1);
    if (text.ends_with('?')) return true;
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    for (auto word : {"como ", "quando ", "qual ", "quais ", "onde ", "quem ", "quanto ",
                      "quantos ", "por que ", "porque ", "o que ", "o quê ", "what ", "how ",
                      "when ", "why ", "where ", "who "})
        if (text.starts_with(word)) return true;
    return false;
}

enum class Phase { Idle, Suggest, Working, Searching, Response };

struct Reply {
    Phase phase;
    std::string_view summary;
    std::string_view detail;
};

// Replace this provider with daemon events keyed by request id. No model,
// external service, clipboard access or action dispatch in the simulation.
struct Demo {
    static constexpr double searching = 56.146 - 54.557;
    static constexpr double response = 58.641 - 54.557;
    Reply at(double elapsed) const {
        if (elapsed < searching) return {Phase::Working, {}, {}};
        if (elapsed < response) return {Phase::Searching, {}, {}};
        return {Phase::Response, search_core::tr("Simulated answer"),
                search_core::tr("Sample forecast for tomorrow\n22° / 13°     Light rain")};
    }
};
}
