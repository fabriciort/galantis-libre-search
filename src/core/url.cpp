#include "url.h"

#include "text.h"

#include <stdexcept>

namespace search_core {
namespace {

int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool unreserved(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '.' || c == '-' || c == '~';
}

bool is_scheme(std::string_view text)
{
    if (text.empty() || !((text[0] >= 'a' && text[0] <= 'z') || (text[0] >= 'A' && text[0] <= 'Z')))
        return false;
    for (const char c : text) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.'))
            return false;
    }
    return true;
}

} // namespace

std::string percent_encode(std::string_view text, std::string_view safe, bool plus)
{
    static constexpr char digits[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size());
    for (const unsigned char c : text) {
        if (unreserved(static_cast<char>(c)) || safe.find(static_cast<char>(c)) != std::string_view::npos) {
            out += static_cast<char>(c);
        } else if (plus && c == ' ') {
            out += '+';
        } else {
            out += '%';
            out += digits[c >> 4];
            out += digits[c & 0x0F];
        }
    }
    return out;
}

std::string percent_decode(std::string_view text, bool plus)
{
    std::string bytes;
    bytes.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const int high = hex_value(text[i + 1]);
            const int low = hex_value(text[i + 2]);
            if (high >= 0 && low >= 0) {
                bytes += static_cast<char>((high << 4) | low);
                i += 2;
                continue;
            }
        }
        bytes += plus && text[i] == '+' ? ' ' : text[i];
    }
    return utf8_sanitize(bytes, true);
}

QueryPairs parse_qs(std::string_view query)
{
    QueryPairs out;
    for (const std::string& field : split(query, "&")) {
        if (field.empty())
            continue;
        const size_t equals = field.find('=');
        const std::string name = percent_decode(field.substr(0, equals == std::string::npos ? field.size() : equals), true);
        if (equals == std::string::npos)
            continue;
        const std::string value = percent_decode(field.substr(equals + 1), true);
        if (value.empty())
            continue;
        out.emplace_back(name, value);
    }
    return out;
}

std::string urlencode(const QueryPairs& pairs)
{
    std::string out;
    for (const auto& [name, value] : pairs) {
        if (!out.empty())
            out += '&';
        out += percent_encode(name) + "=" + percent_encode(value);
    }
    return out;
}

UrlParts urlsplit(std::string_view url)
{
    UrlParts parts;
    if (const size_t colon = url.find(':'); colon > 0 && is_scheme(url.substr(0, colon))) {
        parts.scheme = lower(url.substr(0, colon));
        url = url.substr(colon + 1);
    }
    if (starts_with(url, "//")) {
        size_t end = url.size();
        for (const char delimiter : {'/', '?', '#'}) {
            const size_t at = url.find(delimiter, 2);
            if (at != std::string_view::npos && at < end)
                end = at;
        }
        parts.netloc = std::string(url.substr(2, end - 2));
        url = url.substr(end);
        const bool open = parts.netloc.find('[') != std::string::npos;
        const bool close = parts.netloc.find(']') != std::string::npos;
        if (open != close)
            throw std::invalid_argument("Invalid IPv6 URL");
    }
    if (const size_t hash = url.find('#'); hash != std::string_view::npos) {
        parts.fragment = std::string(url.substr(hash + 1));
        url = url.substr(0, hash);
    }
    if (const size_t question = url.find('?'); question != std::string_view::npos) {
        parts.query = std::string(url.substr(question + 1));
        url = url.substr(0, question);
    }
    parts.path = std::string(url);
    return parts;
}

} // namespace search_core
