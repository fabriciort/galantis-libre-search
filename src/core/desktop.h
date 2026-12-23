// Desktop entry reader with the behaviour of
// configparser.RawConfigParser(interpolation=None, strict=False), which
// the application used to read .desktop files.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace search_core {

class IniFile {
public:
    // Parses text. Nullopt when configparser would raise, so the file is skipped.
    static std::optional<IniFile> parse(std::string_view text);

    // The value of a key in a section; keys match without regard to case.
    // Null when the section or the key is absent.
    const std::string* get(std::string_view section, std::string_view key) const;
    bool has_section(std::string_view section) const;

private:
    struct Entry {
        std::string key; // already lower-cased
        std::string value;
    };
    struct Section {
        std::string name;
        std::vector<Entry> entries;
    };
    std::vector<Section> sections_;
};

} // namespace search_core
