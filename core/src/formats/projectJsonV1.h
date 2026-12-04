#pragma once

/**
 * @file formats/projectJsonV1.h
 * @brief Чтение старого проекта JSON v1, где конфигурация записана деревом XML-узлов.
 *
 * v1 остаётся только читаемым: новые проекты хранят модель (v2). Разбор живёт в formats/,
 * чтобы документ конфигурации не зависел от pugixml.
 */

#include <nlohmann/json.hpp>

#include <string>

namespace harmony::formats {

/// Восстанавливает текст UserConfiguration.xml из дерева узлов проекта v1.
/// @throws std::runtime_error — дерево испорчено или слишком глубоко.
[[nodiscard]] std::string projectV1Xml(const nlohmann::json& nodes);

} // namespace harmony::formats
