// JSON helpers on top of the toolkit's Value type: the compact form used on
// the wires, and the indented form that matches json.dumps(..., indent=2,
// ensure_ascii=False) that the Python implementation wrote to disk.
#pragma once

#include <base/json.h>

#include <string>
#include <string_view>
#include <vector>

namespace search_core {

using Json = cutefish::base::json::Value;

// json.dumps(value, indent=indent, ensure_ascii=False).
std::string json_dump_python(const Json& value, int indent = 2);
// json.dumps(value) with the default separators, on one line.
std::string json_dump_line(const Json& value);

// Python truthiness for the values that reach configuration files.
bool json_truthy(const Json& value);
// A string member, or the fallback when absent or of another type.
std::string json_string(const Json& object, std::string_view key, std::string_view fallback = {});
// An array of strings; non-string elements are skipped.
std::vector<std::string> json_string_list(const Json& value);

} // namespace search_core
