#include "dictionary.h"

#include "identity.h"
#include "json_util.h"
#include "platform.h"
#include "text.h"
#include "url.h"

#include <algorithm>
#include <array>

namespace search_core {
namespace {

// The word characters of [a-zA-ZÀ-ÿ'-]. The range is by code point, so it
// covers the Latin-1 letters and punctuation between U+00C0 and U+00FF.
bool word_char(char32_t c)
{
    return (c >= U'A' && c <= U'Z') || (c >= U'a' && c <= U'z') || (c >= 0xC0 && c <= 0xFF)
        || c == U'\'' || c == U'-';
}

char32_t ascii_lower(char32_t c)
{
    return (c >= U'A' && c <= U'Z') ? c + 0x20 : c;
}

bool keyword_at(const std::u32string& text, size_t pos, std::string_view keyword)
{
    if (pos + keyword.size() > text.size())
        return false;
    for (size_t i = 0; i < keyword.size(); ++i) {
        if (ascii_lower(text[pos + i]) != static_cast<char32_t>(keyword[i]))
            return false;
    }
    return true;
}

std::optional<std::string> decode_utf8(std::string_view bytes)
{
    const std::string decoded = utf8_sanitize(bytes, false);
    if (decoded.size() != bytes.size())
        return std::nullopt;
    return decoded;
}

} // namespace

std::optional<std::string> parse_define_query(std::string_view query)
{
    const std::u32string text = to_utf32(query);
    size_t pos = 0;
    while (pos < text.size() && is_space(text[pos]))
        ++pos;

    static constexpr std::array<std::string_view, 4> keywords = {
        "definition", "definir", "significado", "define",
    };
    size_t after_keyword = std::string::npos;
    for (const std::string_view keyword : keywords) {
        if (keyword_at(text, pos, keyword)) {
            after_keyword = pos + keyword.size();
            break;
        }
    }
    if (after_keyword == std::string::npos)
        return std::nullopt;
    if (after_keyword >= text.size() || !is_space(text[after_keyword]))
        return std::nullopt;
    pos = after_keyword;
    while (pos < text.size() && is_space(text[pos]))
        ++pos;

    const size_t word_start = pos;
    while (pos < text.size() && word_char(text[pos]))
        ++pos;
    const size_t count = pos - word_start;
    if (count < 2 || count > 40)
        return std::nullopt;
    while (pos < text.size() && is_space(text[pos]))
        ++pos;
    if (pos != text.size())
        return std::nullopt;

    return strip(to_utf8(text.substr(word_start, count)));
}

std::optional<DictionaryResult> lookup_word(const std::string& word, bool allow_online)
{
    // 1. Local `dict` client, when dictd/wordnet is installed.
    if (which("dict")) {
        const auto output = run_capture({"dict", "-d", "wn", word}, std::chrono::milliseconds(1500));
        if (output && output->status == 0) {
            if (const auto decoded = decode_utf8(output->out)) {
                std::vector<std::string> lines;
                for (const std::string& line : splitlines(*decoded)) {
                    if (line.empty() || starts_with(line, "1 definition"))
                        continue;
                    const std::string trimmed = strip(line);
                    if (!trimmed.empty())
                        lines.push_back(trimmed);
                }
                std::vector<std::string> slice;
                for (size_t i = 1; i < lines.size() && i < 6; ++i)
                    slice.push_back(lines[i]);
                const std::string snippet = cp_slice(join(slice, " "), 0, 320);
                if (!snippet.empty()) {
                    DictionaryResult result;
                    result.word = word;
                    result.part_of_speech = "WordNet";
                    result.definition = snippet;
                    result.source = "dictd";
                    return result;
                }
            }
        }
    }

    // 2. Optional online dictionary fallback.
    if (!allow_online)
        return std::nullopt;
    const std::string url = "https://api.dictionaryapi.dev/api/v2/entries/en/" + percent_encode(lower(word), "/");
    const auto response = run_capture(
        {"curl", "-sS", "-f", "-L", "--proto", "=https", "--proto-redir", "=https",
         "--max-redirs", "3", "--max-filesize", "1048576", "--max-time", "2", "-A", kPackage, url},
        std::chrono::milliseconds(2200), {}, 1u << 20);
    if (!response || response->status != 0)
        return std::nullopt;
    const auto body = decode_utf8(response->out);
    if (!body)
        return std::nullopt;
    const auto data = Json::parse(*body);
    if (!data || !data->isArray() || data->toArray().empty())
        return std::nullopt;

    const Json& entry = data->toArray().front();
    if (!entry.isObject())
        return std::nullopt;
    const Json empty;
    const Json& phonetic = entry.contains("phonetic") ? entry["phonetic"] : empty;
    if (!entry.contains("meanings"))
        return std::nullopt;
    const Json& meanings = entry["meanings"];
    if (!meanings.isArray() || meanings.toArray().empty())
        return std::nullopt;
    const Json& meaning = meanings.toArray().front();
    if (!meaning.isObject())
        return std::nullopt;
    const Json& pos = meaning.contains("partOfSpeech") ? meaning["partOfSpeech"] : empty;
    if (!meaning.contains("definitions"))
        return std::nullopt;
    const Json& definitions = meaning["definitions"];
    if (!definitions.isArray() || definitions.toArray().empty())
        return std::nullopt;
    const Json& definition = definitions.toArray().front();
    if (!definition.isObject())
        return std::nullopt;

    DictionaryResult result;
    const Json& word_value = entry.contains("word") ? entry["word"] : empty;
    result.word = json_truthy(word_value) ? json_string(entry, "word") : word;
    result.phonetic = json_truthy(phonetic) ? json_string(entry, "phonetic") : "";
    result.part_of_speech = json_truthy(pos) ? json_string(meaning, "partOfSpeech") : "";
    result.definition = json_string(definition, "definition");
    result.example = json_string(definition, "example");
    result.source = "dictionaryapi.dev";
    return result;
}

std::optional<std::string> is_direct_url(std::string_view query)
{
    const std::string q = strip(query);
    const std::u32string text = to_utf32(q);

    auto all_non_space = [&](size_t from) {
        for (size_t i = from; i < text.size(); ++i) {
            if (is_space(text[i]))
                return false;
        }
        return true;
    };

    // ^https?://\S+$
    for (const std::string_view scheme : {"http://", "https://"}) {
        if (keyword_at(text, 0, scheme)) {
            const size_t rest = scheme.size();
            if (rest < text.size() && all_non_space(rest))
                return q;
            break;
        }
    }

    // ^[a-z0-9-]+(?:\.[a-z0-9-]+)+(?:/\S*)?$
    auto label_char = [](char32_t c) {
        return (c >= U'a' && c <= U'z') || (c >= U'0' && c <= U'9') || c == U'-';
    };
    size_t pos = 0;
    auto consume_label = [&]() {
        const size_t start = pos;
        while (pos < text.size() && label_char(ascii_lower(text[pos])))
            ++pos;
        return pos > start;
    };
    bool ok = consume_label();
    size_t dots = 0;
    while (ok && pos < text.size() && text[pos] == U'.') {
        ++pos;
        ok = consume_label();
        ++dots;
    }
    if (ok && dots > 0) {
        if (pos < text.size() && text[pos] == U'/') {
            ++pos;
            ok = all_non_space(pos);
        } else {
            ok = pos == text.size();
        }
        if (ok) {
            const std::vector<std::string> parts = split(q, "/");
            const std::string host = parts.empty() ? q : parts.front();
            const std::vector<std::string> labels = split(host, ".");
            const std::string tld = lower(labels.empty() ? host : labels.back());
            static constexpr std::array<std::string_view, 14> known = {
                "com", "org", "net", "io", "dev", "br", "gov",
                "edu", "ai", "app", "co", "me", "gg", "tv",
            };
            for (const std::string_view candidate : known) {
                if (tld == candidate)
                    return "https://" + q;
            }
        }
    }
    return std::nullopt;
}

} // namespace search_core
