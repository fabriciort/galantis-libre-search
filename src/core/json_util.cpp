#include "json_util.h"

#include <charconv>
#include <cmath>
#include <cstdio>

namespace search_core {
namespace {

void dump_string(std::string& out, const std::string& text)
{
    out += '"';
    for (const unsigned char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof buffer, "\\u%04x", c);
                out += buffer;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    out += '"';
}

// Python writes integral floats without a decimal point up to 1e16.
void dump_number(std::string& out, double number)
{
    if (std::isfinite(number) && number == std::trunc(number) && std::abs(number) < 1e16) {
        out += std::to_string(static_cast<long long>(number));
        return;
    }
    if (std::isnan(number) || std::isinf(number)) {
        out += "null"; // json.dumps would write Infinity; never reachable for config
        return;
    }
    char buffer[64];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, number);
    out.append(buffer, result.ptr);
}

void dump(std::string& out, const Json& value, int indent, int depth)
{
    switch (value.type()) {
    case Json::Type::Null:
        out += "null";
        return;
    case Json::Type::Bool:
        out += value.toBool() ? "true" : "false";
        return;
    case Json::Type::Number:
        dump_number(out, value.toDouble());
        return;
    case Json::Type::String:
        dump_string(out, value.toString());
        return;
    case Json::Type::Array: {
        const auto& items = value.toArray();
        if (items.empty()) {
            out += "[]";
            return;
        }
        out += '[';
        const std::string inner(static_cast<size_t>(indent) * static_cast<size_t>(depth + 1), ' ');
        for (size_t i = 0; i < items.size(); ++i) {
            if (i)
                out += ',';
            out += '\n';
            out += inner;
            dump(out, items[i], indent, depth + 1);
        }
        out += '\n';
        out.append(static_cast<size_t>(indent) * static_cast<size_t>(depth), ' ');
        out += ']';
        return;
    }
    case Json::Type::Object: {
        const auto& members = value.toObject();
        if (members.empty()) {
            out += "{}";
            return;
        }
        out += '{';
        const std::string inner(static_cast<size_t>(indent) * static_cast<size_t>(depth + 1), ' ');
        for (size_t i = 0; i < members.size(); ++i) {
            if (i)
                out += ',';
            out += '\n';
            out += inner;
            dump_string(out, members[i].first);
            out += ": ";
            dump(out, members[i].second, indent, depth + 1);
        }
        out += '\n';
        out.append(static_cast<size_t>(indent) * static_cast<size_t>(depth), ' ');
        out += '}';
        return;
    }
    }
}

} // namespace

std::string json_dump_python(const Json& value, int indent)
{
    std::string out;
    dump(out, value, indent, 0);
    return out;
}

std::string json_dump_line(const Json& value)
{
    return value.serialize(true);
}

bool json_truthy(const Json& value)
{
    switch (value.type()) {
    case Json::Type::Null:
        return false;
    case Json::Type::Bool:
        return value.toBool();
    case Json::Type::Number:
        return value.toDouble() != 0;
    case Json::Type::String:
        return !value.toString().empty();
    case Json::Type::Array:
        return !value.toArray().empty();
    case Json::Type::Object:
        return !value.toObject().empty();
    }
    return false;
}

std::string json_string(const Json& object, std::string_view key, std::string_view fallback)
{
    const std::string name(key);
    return object.contains(name) ? object[name].toString(std::string(fallback)) : std::string(fallback);
}

std::vector<std::string> json_string_list(const Json& value)
{
    std::vector<std::string> out;
    if (!value.isArray())
        return out;
    for (const Json& item : value.toArray()) {
        if (item.isString())
            out.push_back(item.toString());
    }
    return out;
}

} // namespace search_core
