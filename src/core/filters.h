// The filters of the search and the words that select them.
//
// English and Portuguese words always work, in any language of the interface.
// The current catalog may add its own.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

struct FilterInfo {
    std::string_view key;
    const char* label;    // untranslated: "Images"
    const char* singular; // untranslated: "Image"
    std::string_view mime;
    std::vector<std::string_view> words;
};

const std::vector<FilterInfo>& filters();
const FilterInfo* find_filter(std::string_view key);
// The filter that `word`, in lower case, names exactly.
const FilterInfo* filter_for_word(std::string_view word);
// Whether a word of the filter starts with `beginning`.
bool filter_word_starts(const FilterInfo& filter, std::string_view beginning);

// Whether `name`, in lower case, is the scope before a colon: "kind", "tipo".
bool is_kind_scope(std::string_view name);
// The same for searches by the name only: "name", "nome", "title", "título".
bool is_name_scope(std::string_view name);

struct TypedFilter {
    std::string key;    // of the filter, or "name"
    std::string label;  // translated
    std::string prefix; // what the search receives before the text
    std::string rest;   // the text after the filter
};
// "kind:image cat", complete up to the space, or "name:cat".
std::optional<TypedFilter> typed_filter(std::string_view text, bool singular_label = false);

} // namespace search_core
