#include "plist.h"

#include "text.h"
#include "xml.h"

#include <cstring>

namespace search_core {
namespace {

bool tag(const std::string& name, const char* expected)
{
    return name == expected;
}

// <plist><dict><key>k</key><string>v</string>...</dict></plist>
std::optional<Plist> parse_xml(std::string_view document)
{
    const auto root = xml_parse(document);
    if (!root)
        return std::nullopt;
    const XmlNode* container = &*root;
    if (tag(container->name, "plist"))
        container = container->children.empty() ? nullptr : &container->children.front();
    if (!container || !tag(container->name, "dict"))
        return std::nullopt;
    Plist out;
    for (size_t i = 0; i + 1 < container->children.size(); i += 2) {
        const XmlNode& key = container->children[i];
        const XmlNode& value = container->children[i + 1];
        if (tag(key.name, "key") && tag(value.name, "string"))
            out[key.text] = value.text;
    }
    return out;
}

struct BinaryPlist {
    std::string_view data;
    size_t offset_size = 0;
    size_t ref_size = 0;
    size_t count = 0;
    size_t offsets_at = 0;
    int depth = 0;

    size_t read_size(size_t bytes, size_t& at) const
    {
        size_t value = 0;
        for (size_t i = 0; i < bytes; ++i)
            value = (value << 8) | static_cast<unsigned char>(data[at++]);
        return value;
    }

    bool valid() const
    {
        return offset_size >= 1 && offset_size <= 8 && ref_size >= 1 && ref_size <= 8 && count < (1u << 24)
            && offsets_at + count * offset_size <= data.size();
    }

    size_t object_offset(size_t ref) const
    {
        size_t at = offsets_at + ref * offset_size;
        return read_size(offset_size, at);
    }

    // Length from the low nibble, or from the integer object that follows it.
    bool read_length(unsigned char marker, size_t& at, size_t& length) const
    {
        length = marker & 0x0F;
        if (length != 0x0F)
            return true;
        if (at >= data.size())
            return false;
        const unsigned char next = static_cast<unsigned char>(data[at++]);
        if ((next >> 4) != 0x1)
            return false;
        const size_t bytes = 1u << (next & 0x0F);
        if (bytes > 8 || at + bytes > data.size())
            return false;
        length = read_size(bytes, at);
        return true;
    }

    std::optional<std::string> read_string(unsigned char marker, size_t& at) const
    {
        size_t length = 0;
        if (!read_length(marker, at, length))
            return std::nullopt;
        const bool wide = (marker >> 4) == 0x6;
        if (length > data.size() - at || (wide && length > (data.size() - at) / 2))
            return std::nullopt;
        if (!wide)
            return std::string(data.substr(at, length));
        std::u32string wide_text;
        for (size_t i = 0; i < length; ++i) {
            char32_t unit = static_cast<char32_t>((static_cast<unsigned char>(data[at + 2 * i]) << 8) | static_cast<unsigned char>(data[at + 2 * i + 1]));
            if (unit >= 0xD800 && unit <= 0xDBFF && i + 1 < length) {
                const char32_t low = static_cast<char32_t>((static_cast<unsigned char>(data[at + 2 * i + 2]) << 8) | static_cast<unsigned char>(data[at + 2 * i + 3]));
                if (low >= 0xDC00 && low <= 0xDFFF) {
                    unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                    ++i;
                }
            }
            wide_text.push_back(unit);
        }
        return to_utf8(wide_text);
    }

    // Reads object `ref` as a dictionary of string values.
    std::optional<Plist> read_dict(size_t ref)
    {
        Plist out;
        if (depth > 64 || ref >= count)
            return std::nullopt;
        ++depth;
        size_t at = object_offset(ref);
        if (at >= data.size())
            return std::nullopt;
        const unsigned char marker = static_cast<unsigned char>(data[at++]);
        if ((marker >> 4) != 0xD)
            return std::nullopt;
        size_t length = 0;
        if (!read_length(marker, at, length) || length > (data.size() - at) / (2 * ref_size))
            return std::nullopt;
        // A dictionary stores all key references first, then all value references.
        std::vector<size_t> keys;
        std::vector<size_t> values;
        for (size_t i = 0; i < length; ++i)
            keys.push_back(read_size(ref_size, at));
        for (size_t i = 0; i < length; ++i)
            values.push_back(read_size(ref_size, at));
        for (size_t i = 0; i < length; ++i) {
            if (keys[i] >= count || values[i] >= count)
                continue;
            size_t key_at = object_offset(keys[i]);
            const unsigned char key_marker = key_at < data.size() ? static_cast<unsigned char>(data[key_at++]) : 0;
            size_t value_at = object_offset(values[i]);
            const unsigned char value_marker = value_at < data.size() ? static_cast<unsigned char>(data[value_at++]) : 0;
            const auto key = read_string(key_marker, key_at);
            const auto value = read_string(value_marker, value_at);
            const bool string_value = (value_marker >> 4) == 0x5 || (value_marker >> 4) == 0x6;
            if (key && value && string_value)
                out[*key] = *value;
        }
        --depth;
        return out;
    }
};

std::optional<Plist> parse_binary(std::string_view data)
{
    // bplist00, then objects, then offsets, then a 32-byte trailer.
    constexpr size_t trailer_size = 32;
    if (data.size() < 9 + trailer_size)
        return std::nullopt;
    const size_t trailer = data.size() - trailer_size;
    BinaryPlist reader;
    reader.data = data;
    reader.offset_size = static_cast<unsigned char>(data[trailer + 6]);
    reader.ref_size = static_cast<unsigned char>(data[trailer + 7]);
    size_t trailer_at = trailer + 8;
    reader.count = reader.read_size(8, trailer_at);
    trailer_at = trailer + 16;
    const size_t top = reader.read_size(8, trailer_at);
    trailer_at = trailer + 24;
    reader.offsets_at = reader.read_size(8, trailer_at);
    if (!reader.valid() || top >= reader.count)
        return std::nullopt;
    return reader.read_dict(top);
}

} // namespace

std::optional<Plist> read_plist(const fs::path& path)
{
    const auto contents = read_file(path);
    if (!contents)
        return std::nullopt;
    if (starts_with(*contents, "bplist00"))
        return parse_binary(*contents);
    return parse_xml(*contents);
}

} // namespace search_core
