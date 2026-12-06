#include "harmony/core/remoteCatalog.h"

#include "harmony/core/remoteProfile.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <optional>

namespace harmony {

std::span<const RemoteModel> remoteCatalog() {
    static const std::array models = {
#include "harmony/core/remoteCatalog.inc"
    };
    return models;
}

const RemoteModel* catalogModel(std::string_view id) {
    static const RemoteModel automatic{.id = "auto",
                                       .name = "Automatic detection",
                                       .skins = {},
                                       .architecture = 0,
                                       .link = LinkKind::None,
                                       .readable = true,
                                       .rawRestore = true,
                                       .configWriteTested = false,
                                       .maxDevices = 0,
                                       .maxDevicesSource = "",
                                       .maxCommandsPerDevice = 0,
                                       .maxCommandsPerDeviceSource = "",
                                        .viewGroup = ""};
    if (id == "auto") return &automatic;
    for (const auto& model : remoteCatalog())
        if (model.id == id) return &model;
    return nullptr;
}

const RemoteModel* catalogModelBySkin(int skin) {
    for (const auto& model : remoteCatalog())
        if (std::ranges::find(model.skins, skin) != model.skins.end()) return &model;
    return nullptr;
}

const RemoteModel* hubModel() {
    for (const auto& model : remoteCatalog())
        if (model.hubDefault) return &model;
    return nullptr;
}

std::span<const ViewGroup> viewGroups() {
    static const std::array groups = {
#include "harmony/core/viewGroups.inc"
    };
    return groups;
}

const ViewGroup* viewGroup(std::string_view modelId) {
    const auto* model = catalogModel(normalizedModelId(modelId));
    if (model == nullptr || model->viewGroup.empty()) return nullptr;
    for (const auto& group : viewGroups())
        if (group.name == model->viewGroup) return &group;
    return nullptr;
}

std::optional<LinkKind> linkFromName(std::string_view name) {
    for (const auto& item : kLinkNames) {
        if (item != name) continue;
        if (item == "none") return LinkKind::None;
        if (item == "usb-net") return LinkKind::UsbNet;
        if (item == "usb-hid") return LinkKind::UsbHid;
        if (item == "mh") return LinkKind::Mh;
        return LinkKind::Hub;
    }
    return std::nullopt;
}

std::string_view linkName(LinkKind link) {
    switch (link) {
        case LinkKind::UsbNet: return "usb-net";
        case LinkKind::UsbHid: return "usb-hid";
        case LinkKind::Mh:     return "mh";
        case LinkKind::Hub:    return "hub";
        case LinkKind::None:   break;
    }
    return "none";
}

/**
 * @brief Способ связи модели: значение `connection.driver` профиля, если оно задано,
 * иначе — каталог (W3, решено владельцем 22.11).
 * @param modelId Id модели; пустой id — каталог (для `auto` он отвечает через catalogModel).
 * @return Способ связи; неизвестная модель без поля в файле — `LinkKind::None`.
 */
LinkKind modelLink(std::string_view modelId) {
    if (const auto* profile = remoteProfile(modelId)) {
        if (const auto kind = linkFromName(profile->driver)) return *kind;
    }
    const auto* model = catalogModel(modelId);
    return model != nullptr ? model->link : LinkKind::None;
}

bool usesUsbNet(std::string_view modelId) { return modelLink(modelId) == LinkKind::UsbNet; }

// U10 п. 1: список для общих текстов строится из строк каталога — имён моделей в коде нет.
// Файл пользователя (`connection.driver`) список не меняет: текст говорит о знании каталога (W3).
std::vector<std::string_view> catalogModelIdsWithLink(LinkKind link) {
    std::vector<std::string_view> ids;
    for (const auto& model : remoteCatalog())
        if (model.link == link) ids.push_back(model.id);
    return ids;
}

std::string normalizedModelId(std::string_view id) {
    std::string result(id);
    std::ranges::transform(result, result.begin(),
                           [](unsigned char symbol) { return static_cast<char>(std::tolower(symbol)); });
    return result;
}

std::string modelDisplayName(std::string_view modelId) {
    if (modelId.empty()) return {};
    if (const auto* model = catalogModel(modelId)) return std::string(model->name);
    if (const auto* profile = remoteProfile(modelId)) return profile->name;
    return std::string(modelId);
}

} // namespace harmony
