#include "desktop.h"

#include "text.h"

namespace search_core {
namespace {

bool comment(std::string_view value)
{
    return !value.empty() && (value.front() == '#' || value.front() == ';');
}

} // namespace

std::optional<IniFile> IniFile::parse(std::string_view text)
{
    IniFile ini;
    Section* current = nullptr;
    std::string* open_value = nullptr; // value that continuation lines extend
    size_t indent_level = 0;

    for (const std::string& raw : splitlines(text)) {
        const std::string value = strip(raw);
        const bool is_comment = comment(value);
        if (value.empty() || is_comment) {
            // A blank line inside a value keeps the value open; a comment ends it.
            if (is_comment)
                open_value = nullptr;
            continue;
        }
        const size_t cur_indent = raw.find_first_not_of(" \t");
        if (current && open_value && cur_indent != std::string::npos && cur_indent > indent_level) {
            *open_value += "\n" + value;
            continue;
        }
        indent_level = cur_indent == std::string::npos ? 0 : cur_indent;
        open_value = nullptr;

        if (value.front() == '[') {
            const size_t close = value.rfind(']');
            if (close == std::string::npos || close < 2)
                return std::nullopt; // the header must contain at least one character
            const std::string name = value.substr(1, close - 1);
            current = nullptr;
            for (Section& section : ini.sections_) {
                if (section.name == name)
                    current = &section; // strict=False merges repeated sections
            }
            if (!current) {
                ini.sections_.push_back(Section{name, {}});
                current = &ini.sections_.back();
            }
            continue;
        }
        if (!current)
            return std::nullopt; // MissingSectionHeaderError

        const size_t colon = value.find(':');
        const size_t equals = value.find('=');
        size_t delimiter = colon;
        if (equals < delimiter)
            delimiter = equals;
        if (delimiter == std::string::npos)
            return std::nullopt; // ParsingError
        const std::string key = lower(strip(value.substr(0, delimiter)));
        const std::string content = strip(value.substr(delimiter + 1));
        open_value = nullptr;
        for (Entry& entry : current->entries) {
            if (entry.key == key)
                open_value = &entry.value; // a repeated key replaces the earlier one
        }
        if (!open_value) {
            current->entries.push_back(Entry{key, content});
            open_value = &current->entries.back().value;
        } else {
            *open_value = content;
        }
    }
    return ini;
}

const std::string* IniFile::get(std::string_view section, std::string_view key) const
{
    for (const Section& candidate : sections_) {
        if (candidate.name != section)
            continue;
        const std::string lowered = lower(key);
        for (const Entry& entry : candidate.entries) {
            if (entry.key == lowered)
                return &entry.value;
        }
        return nullptr;
    }
    return nullptr;
}

bool IniFile::has_section(std::string_view section) const
{
    for (const Section& candidate : sections_) {
        if (candidate.name == section)
            return true;
    }
    return false;
}

} // namespace search_core
