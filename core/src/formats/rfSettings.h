#pragma once

/**
 * @file formats/rfSettings.h
 * @brief platformconfig/XmlUserRfSetting.xml: какие устройства привязаны к RF-бластеру.
 */

#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>

namespace harmony::formats {

/// Сведения о RF-бластере из файла настроек пульта.
struct RfSettings {
    bool blaster = false;              ///< Есть излучатель, кроме переднего ИК пульта
    std::set<std::string> mappedDevices; ///< Id устройств, привязанных к бластеру
};

/// Разбирает файл; nullopt — файл повреждён или это не XmlUserRfSetting.
[[nodiscard]] std::optional<RfSettings> parseRfSettings(std::span<const std::uint8_t> bytes);

} // namespace harmony::formats
