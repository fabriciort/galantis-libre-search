// The parts of urllib.parse the application used: percent-encoding, query
// strings and splitting a URL into its components.
#pragma once

#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace search_core {

// urllib.parse.quote(): keeps letters, digits, "_.-~" and `safe`. With
// `plus`, spaces become "+" (quote_plus).
std::string percent_encode(std::string_view text, std::string_view safe = {}, bool plus = false);
// urllib.parse.unquote() / unquote_plus(): undecodable UTF-8 becomes U+FFFD.
std::string percent_decode(std::string_view text, bool plus = false);

using QueryPairs = std::vector<std::pair<std::string, std::string>>;
// urllib.parse.parse_qs(): non-blank values, in the order they appear.
QueryPairs parse_qs(std::string_view query);
// urllib.parse.urlencode(pairs) with quote_via=quote.
std::string urlencode(const QueryPairs& pairs);

struct UrlParts {
    std::string scheme;
    std::string netloc;
    std::string path;
    std::string query;
    std::string fragment;
};
// urllib.parse.urlsplit(); throws std::invalid_argument for the inputs it rejects.
UrlParts urlsplit(std::string_view url);

} // namespace search_core
