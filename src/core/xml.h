// A small XML reader, enough for property lists and XDG bookmark files:
// elements, attributes, character data, comments, processing instructions,
// DOCTYPE declarations and CDATA sections.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace search_core {

struct XmlNode {
    std::string name;
    std::vector<std::pair<std::string, std::string>> attributes;
    std::vector<XmlNode> children;
    std::string text; // character data directly inside the element

    // The first child element with this name, or null.
    const XmlNode* child(std::string_view child_name) const;
    // The value of an attribute, or null.
    const std::string* attribute(std::string_view attribute_name) const;
};

// Parses one document and returns its root element. Nullopt when the
// markup is not well-formed.
std::optional<XmlNode> xml_parse(std::string_view document);

} // namespace search_core
