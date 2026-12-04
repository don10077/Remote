/**
 * @file formats/rfSettings.cpp
 * @brief Разбор XmlUserRfSetting.xml: бластер и карта «устройство → излучатель».
 */

#include "rfSettings.h"

#include <pugixml.hpp>

namespace harmony::formats {

std::optional<RfSettings> parseRfSettings(std::span<const std::uint8_t> bytes) {
    pugi::xml_document document;
    if (!document.load_buffer(bytes.data(), bytes.size())) {
        return std::nullopt;
    }
    const pugi::xml_node info = document.child("RemoteInfo");
    if (!info) {
        return std::nullopt;
    }
    RfSettings settings;
    // Бластер — любой излучатель, кроме переднего ИК пульта (Guid «0»).
    for (const pugi::xml_node controller : info.child("Controllers").children("Controller")) {
        if (std::string_view(controller.child("Guid").text().get()) != "0") {
            settings.blaster = true;
        }
    }
    for (const pugi::xml_node controller : info.child("Controller2UserDeviceMap").children("Controller")) {
        for (const pugi::xml_node device : controller.children("Device")) {
            settings.mappedDevices.insert(device.child("UserDeviceId").text().get());
        }
    }
    return settings;
}

} // namespace harmony::formats
