#include "xml.h"

#include "text.h"

#include <cstdio>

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

void append_utf8(std::string& out, unsigned long code_point)
{
    if (code_point < 0x80) {
        out += static_cast<char>(code_point);
    } else if (code_point < 0x800) {
        out += static_cast<char>(0xC0 | (code_point >> 6));
        out += static_cast<char>(0x80 | (code_point & 0x3F));
    } else if (code_point < 0x10000) {
        if (code_point >= 0xD800 && code_point <= 0xDFFF)
            code_point = 0xFFFD;
        out += static_cast<char>(0xE0 | (code_point >> 12));
        out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code_point & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (code_point >> 18));
        out += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code_point & 0x3F));
    }
}

// Replaces the predefined and numeric character references.
std::string decode_entities(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '&') {
            out += text[i];
            continue;
        }
        const size_t semicolon = text.find(';', i);
        if (semicolon == std::string_view::npos) {
            out += text[i];
            continue;
        }
        const std::string_view name = text.substr(i + 1, semicolon - i - 1);
        if (name == "amp") out += '&';
        else if (name == "lt") out += '<';
        else if (name == "gt") out += '>';
        else if (name == "quot") out += '"';
        else if (name == "apos") out += '\'';
        else if (name.size() > 1 && name[0] == '#') {
            unsigned long code_point = 0;
            bool valid = true;
            const int base = (name[1] == 'x' || name[1] == 'X') ? 16 : 10;
            const size_t start = base == 16 ? 2 : 1;
            for (size_t digit = start; digit < name.size(); ++digit) {
                const int value = hex_value(name[digit]);
                if (value < 0 || value >= base) {
                    valid = false;
                    break;
                }
                code_point = code_point * static_cast<unsigned long>(base) + static_cast<unsigned long>(value);
            }
            if (valid && name.size() > start && code_point <= 0x10FFFF) {
                append_utf8(out, code_point);
            } else {
                out += text.substr(i, semicolon - i + 1);
            }
        } else {
            out += text.substr(i, semicolon - i + 1);
        }
        i = semicolon;
    }
    return out;
}

bool space(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

struct Cursor {
    std::string_view text;
    size_t pos = 0;

    bool done() const { return pos >= text.size(); }

    // Skips whitespace, comments, CDATA sections (appended to `cdata`) and
    // the declarations that carry no data here.
    bool skip_filler(std::string& cdata)
    {
        for (;;) {
            while (pos < text.size() && space(text[pos]))
                ++pos;
            if (starts_with(text.substr(pos), "<!--")) {
                const size_t end = text.find("-->", pos + 4);
                if (end == std::string_view::npos)
                    return false;
                pos = end + 3;
            } else if (starts_with(text.substr(pos), "<![CDATA[")) {
                const size_t end = text.find("]]>", pos + 9);
                if (end == std::string_view::npos)
                    return false;
                cdata.append(text.substr(pos + 9, end - pos - 9));
                pos = end + 3;
            } else if (starts_with(text.substr(pos), "<?")) {
                const size_t end = text.find("?>", pos + 2);
                if (end == std::string_view::npos)
                    return false;
                pos = end + 2;
            } else if (starts_with(text.substr(pos), "<!")) {
                pos += 2;
                size_t depth = 0;
                while (pos < text.size()) {
                    const char c = text[pos++];
                    if (c == '[') ++depth;
                    else if (c == ']') { if (depth) --depth; }
                    else if (c == '>' && depth == 0) break;
                }
                if (pos > text.size())
                    return false;
            } else {
                return true;
            }
        }
    }
};

std::optional<XmlNode> parse_element(Cursor& cursor);

// Reads the content of an open element until its closing tag.
bool parse_content(Cursor& cursor, XmlNode& node)
{
    for (;;) {
        std::string cdata;
        if (!cursor.skip_filler(cdata))
            return false;
        node.text += cdata;
        if (cursor.done())
            return false;
        const char c = cursor.text[cursor.pos];
        if (c == '<') {
            if (starts_with(cursor.text.substr(cursor.pos), "</")) {
                const size_t end = cursor.text.find('>', cursor.pos + 2);
                if (end == std::string_view::npos)
                    return false;
                const std::string closing = strip(cursor.text.substr(cursor.pos + 2, end - cursor.pos - 2));
                if (closing != node.name)
                    return false;
                cursor.pos = end + 1;
                return true;
            }
            auto child = parse_element(cursor);
            if (!child)
                return false;
            node.children.push_back(std::move(*child));
        } else {
            const size_t end = cursor.text.find('<', cursor.pos);
            if (end == std::string_view::npos)
                return false;
            node.text += decode_entities(cursor.text.substr(cursor.pos, end - cursor.pos));
            cursor.pos = end;
        }
    }
}

std::optional<XmlNode> parse_element(Cursor& cursor)
{
    if (cursor.done() || cursor.text[cursor.pos] != '<')
        return std::nullopt;
    ++cursor.pos;
    const size_t name_end = cursor.text.find_first_of(" \t\r\n/>", cursor.pos);
    if (name_end == std::string_view::npos)
        return std::nullopt;
    XmlNode node;
    node.name = std::string(cursor.text.substr(cursor.pos, name_end - cursor.pos));
    if (node.name.empty())
        return std::nullopt;
    cursor.pos = name_end;
    for (;;) {
        while (cursor.pos < cursor.text.size() && space(cursor.text[cursor.pos]))
            ++cursor.pos;
        if (cursor.done())
            return std::nullopt;
        if (cursor.text[cursor.pos] == '>') {
            ++cursor.pos;
            return parse_content(cursor, node) ? std::optional(std::move(node)) : std::nullopt;
        }
        if (starts_with(cursor.text.substr(cursor.pos), "/>")) {
            cursor.pos += 2;
            return node;
        }
        const size_t name_end = cursor.text.find_first_of("= \t\r\n/>", cursor.pos);
        if (name_end == std::string_view::npos || name_end == cursor.pos)
            return std::nullopt;
        std::string attribute_name(cursor.text.substr(cursor.pos, name_end - cursor.pos));
        cursor.pos = name_end;
        while (cursor.pos < cursor.text.size() && space(cursor.text[cursor.pos]))
            ++cursor.pos;
        if (cursor.done() || cursor.text[cursor.pos] != '=')
            return std::nullopt; // attributes need a value here
        ++cursor.pos;
        while (cursor.pos < cursor.text.size() && space(cursor.text[cursor.pos]))
            ++cursor.pos;
        if (cursor.done() || (cursor.text[cursor.pos] != '"' && cursor.text[cursor.pos] != '\''))
            return std::nullopt;
        const char quote = cursor.text[cursor.pos++];
        const size_t value_end = cursor.text.find(quote, cursor.pos);
        if (value_end == std::string_view::npos)
            return std::nullopt;
        node.attributes.emplace_back(decode_entities(attribute_name), decode_entities(cursor.text.substr(cursor.pos, value_end - cursor.pos)));
        cursor.pos = value_end + 1;
    }
}

} // namespace

const XmlNode* XmlNode::child(std::string_view child_name) const
{
    for (const XmlNode& candidate : children) {
        if (candidate.name == child_name)
            return &candidate;
    }
    return nullptr;
}

const std::string* XmlNode::attribute(std::string_view attribute_name) const
{
    for (const auto& [name, value] : attributes) {
        if (name == attribute_name)
            return &value;
    }
    return nullptr;
}

std::optional<XmlNode> xml_parse(std::string_view document)
{
    if (starts_with(document, "\xEF\xBB\xBF"))
        document.remove_prefix(3);
    Cursor cursor{document};
    std::string cdata;
    if (!cursor.skip_filler(cdata))
        return std::nullopt;
    return parse_element(cursor);
}

} // namespace search_core
