// Property list reader for Reef application bundles (Contents/Info.plist),
// in the XML and binary formats that plistlib reads.
#pragma once

#include "platform.h"

#include <map>
#include <optional>
#include <string>

namespace search_core {

// String values of the top-level dictionary, by key. Other value types are
// left out; the application only reads strings.
using Plist = std::map<std::string, std::string, std::less<>>;

// Nullopt when the file cannot be read or is not a valid property list.
std::optional<Plist> read_plist(const fs::path& path);

} // namespace search_core
