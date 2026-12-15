/**
 * @file formats/projectJsonV1.cpp
 * @brief Чтение старого проекта JSON v1: дерево XML-узлов → текст UserConfiguration.xml.
 */

#include "projectJsonV1.h"

#include "../xmlDom.h"

#include <pugixml.hpp>

#include <stdexcept>

namespace harmony::formats {

namespace {

/// Восстанавливает только данные документа; глубина ограничена для повреждённых проектов.
void decodeNode(pugi::xml_node parent, const nlohmann::json& data, int depth = 0) {
    if (depth > 64) throw std::runtime_error("project tree is too deep");
    const int type = data.at("type").get<int>();
    if (type < pugi::node_element || type > pugi::node_declaration)
        throw std::runtime_error("invalid project node type");
    auto node = parent.append_child(static_cast<pugi::xml_node_type>(type));
    node.set_name(data.at("name").get<std::string>().c_str());
    const auto value = data.at("value").get<std::string>();
    if (!value.empty()) {
        auto text = node.append_child(pugi::node_pcdata);
        text.set_value(value.c_str());
    }
    for (const auto& attr : data.at("attributes")) {
        if (!attr.is_array() || attr.size() != 2) throw std::runtime_error("invalid attributes");
        node.append_attribute(attr.at(0).get<std::string>().c_str()) = attr.at(1).get<std::string>().c_str();
    }
    for (const auto& child : data.at("children")) decodeNode(node, child, depth + 1);
}

} // namespace

std::string projectV1Xml(const nlohmann::json& nodes) {
    if (!nodes.is_array()) throw std::runtime_error("project tree must be an array");
    if (nodes.empty()) return {};
    pugi::xml_document document;
    for (const auto& node : nodes) decodeNode(document, node);
    return detail::saveDom(document);
}

} // namespace harmony::formats
