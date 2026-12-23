#include "mime.h"

#include "platform.h"
#include "text.h"

#include <algorithm>
#include <map>

namespace search_core {
namespace {

// Python's default suffix table, before the system files are merged in.
constexpr std::pair<std::string_view, std::string_view> default_types[] = {
#include "mime_default_table.inc"
};

// Suffixes of compressed files, for which guess_type reports the inner type.
constexpr std::string_view encodings[] = {".gz", ".Z", ".bz2", ".xz", ".br"};

using Alias = std::pair<std::string_view, std::string_view>;

// Short suffixes that Python expands before looking up the type.
constexpr Alias suffix_aliases[] = {
    {".svgz", ".svg.gz"}, {".tgz", ".tar.gz"}, {".taz", ".tar.gz"}, {".tz", ".tar.gz"}, {".tbz2", ".tar.bz2"}, {".txz", ".tar.xz"},
};

// The system files Python reads, in its order. Later files override earlier ones.
constexpr std::string_view system_files[] = {
    "/etc/mime.types", "/etc/httpd/mime.types", "/etc/httpd/conf/mime.types", "/etc/apache/mime.types",
    "/etc/apache2/mime.types", "/usr/local/etc/httpd/conf/mime.types", "/usr/local/lib/netscape/mime.types",
    "/usr/local/etc/httpd/conf/mime.types",
};

using Types = std::map<std::string, std::string, std::less<>>;

void merge_system_file(Types& types, const fs::path& path)
{
    const auto contents = read_file(path);
    if (!contents)
        return;
    for (const std::string& raw : splitlines(*contents)) {
        const std::string line = strip(raw);
        if (line.empty() || line.front() == '#')
            continue;
        const std::vector<std::string> words = split_ws(line);
        if (words.size() < 2)
            continue;
        for (size_t i = 1; i < words.size(); ++i)
            types["." + words[i]] = words[0];
    }
}

const Types& types()
{
    static const Types table = [] {
        Types result;
        for (const auto& [suffix, type] : default_types)
            result.emplace(suffix, type);
        for (const std::string_view file : system_files)
            merge_system_file(result, file);
        return result;
    }();
    return table;
}

bool is_encoding(std::string_view suffix)
{
    for (const std::string_view encoding : encodings) {
        if (suffix == encoding)
            return true;
    }
    return false;
}

} // namespace

std::string guess_mime_type(std::string_view filename)
{
    std::string name(filename);
    std::string suffix = path_suffix(name);
    const auto alias = std::ranges::find(suffix_aliases, lower(suffix), &Alias::first);
    if (alias != std::end(suffix_aliases))
        name += alias->second;
    // The encodings map is case sensitive, the type table is not.
    while (is_encoding(suffix = path_suffix(name))) {
        name = name.substr(0, name.size() - suffix.size());
    }
    const auto& table = types();
    const auto it = table.find(lower(suffix));
    return it == table.end() ? std::string() : it->second;
}

} // namespace search_core
