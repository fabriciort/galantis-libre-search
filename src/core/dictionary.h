// Dictionary lookup (`define <word>`) and URL helpers.
#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace search_core {

struct DictionaryResult {
    std::string word;
    std::string phonetic;
    std::string part_of_speech;
    std::string definition;
    std::string example;
    std::string source = "local";
};

std::optional<std::string> parse_define_query(std::string_view query);
std::optional<DictionaryResult> lookup_word(const std::string& word, bool allow_online = true);
std::optional<std::string> is_direct_url(std::string_view query);

} // namespace search_core
