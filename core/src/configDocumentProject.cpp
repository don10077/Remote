/** @file configDocumentProject.cpp
 * @brief Полный проект и независимая подготовка включённой конфигурации.
 */
#include "configDocumentImpl.h"
#include "harmony/core/formats/digest.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteProfile.h"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace harmony {
namespace {
using Json = nlohmann::json;
constexpr auto kTarget = "HarmonyExportTargetRemote";

/// Представление узлов сохраняет неизвестные поля, порядок, атрибуты и комментарии.
Json encodeNode(pugi::xml_node node) {
    Json out{{"type", static_cast<int>(node.type())}, {"name", node.name()},
             {"value", node.value()}, {"attributes", Json::array()}, {"children", Json::array()}};
    for (const auto& attr : node.attributes()) out["attributes"].push_back({attr.name(), attr.value()});
    for (const auto& child : node.children()) out["children"].push_back(encodeNode(child));
    return out;
}

/// Восстанавливает только данные документа; глубина ограничена для повреждённых проектов.
void decodeNode(pugi::xml_node parent, const Json& data, int depth = 0) {
    if (depth > 64) throw std::runtime_error("project tree is too deep");
    const int type = data.at("type").get<int>();
    if (type < pugi::node_element || type > pugi::node_declaration)
        throw std::runtime_error("invalid project node type");
    auto node = parent.append_child(static_cast<pugi::xml_node_type>(type));
    node.set_name(data.at("name").get<std::string>().c_str());
    node.set_value(data.at("value").get<std::string>().c_str());
    for (const auto& attr : data.at("attributes")) {
        if (!attr.is_array() || attr.size() != 2) throw std::runtime_error("invalid attributes");
        node.append_attribute(attr.at(0).get<std::string>().c_str()) = attr.at(1).get<std::string>();
    }
    for (const auto& child : data.at("children")) decodeNode(node, child, depth + 1);
}

/// Кодирует полный документ, включая неизвестные разделы.
Result<Json> tree(std::string_view xml) {
    if (xml.empty()) return Json::array();
    pugi::xml_document doc;
    if (auto loaded = detail::loadDom(doc, std::string(xml)); !loaded)
        return std::unexpected(loaded.error());
    Json nodes = Json::array();
    for (const auto& node : doc.children()) nodes.push_back(encodeNode(node));
    return nodes;
}

/// Восстанавливает XML для существующего редактора из авторитетных данных JSON.
std::string xmlOf(const Json& nodes) {
    if (!nodes.is_array()) throw std::runtime_error("project tree must be an array");
    if (nodes.empty()) return {};
    pugi::xml_document doc;
    for (const auto& node : nodes) decodeNode(doc, node);
    return detail::saveDom(doc);
}
} // namespace

Result<ConfigDocument::Files> ConfigDocument::documentFiles() const {
    auto files = detail::currentFiles(*impl_);
    if (files) files->actionListsPresent = impl_->actionListsFromSource;
    return files;
}

std::string ConfigDocument::exportTargetRemote() const {
    const auto selected = model().property(kTarget);
    return selected.empty() ? targetRemote() : selected;
}

Result<void> ConfigDocument::setExportTargetRemote(const std::string& id) {
    if (!id.empty() && catalogModel(id) == nullptr && remoteProfile(id) == nullptr)
        return makeError(ErrorCode::Unsupported, "unknown target remote: %1", {id});
    return detail::mutate(*impl_, [&](pugi::xml_node root) -> Result<void> {
        auto properties = root.child("Properties");
        if (!properties) properties = root.prepend_child("Properties");
        detail::setProperty(properties, kTarget, id);
        return {};
    });
}

Result<std::string> ConfigDocument::toProjectJson() const {
    auto files = documentFiles();
    if (!files) return std::unexpected(files.error());
    auto config = tree(files->userConfiguration);
    if (!config) return std::unexpected(config.error());
    auto actions = tree(files->actionLists);
    if (!actions) return std::unexpected(actions.error());
    Json project{{"format", "harmony-project"}, {"version", 1}, {"name", name()},
                 {"configuration", *config}, {"actionLists", *actions},
                 {"actionListsPresent", files->actionListsPresent},
                 {"irProto", formats::base64Encode(files->irProto)},
                 {"ssIr", formats::base64Encode(files->ssIr)}};
    // Основа содержит неизвестные платформенные поля и оригинальный двоичный импорт.
    // При открытии конфигурация и ИК-данные всегда берутся из полей проекта выше.
    if (impl_->package) {
        formats::EzHex base;
        base.header = impl_->package->header;
        base.identity = impl_->package->identity;
        base.payload = formats::writeZip(impl_->package->archive);
        const auto bytes = formats::writeEzHex(base);
        if (!bytes) return std::unexpected(bytes.error());
        project["nativeBase"] = formats::base64Encode(*bytes);
    }
    return project.dump(2) + "\n";
}

Result<ConfigDocument> ConfigDocument::fromProjectJson(std::string_view text) {
    if (text.size() > 128 * 1024 * 1024)
        return makeError(ErrorCode::Format, "project is too large");
    try {
        const auto json = Json::parse(text);
        if (json.at("format") != "harmony-project" || json.at("version") != 1)
            return makeError(ErrorCode::Unsupported, "unsupported project format or version");
        Files files;
        files.userConfiguration = xmlOf(json.at("configuration"));
        files.actionLists = xmlOf(json.at("actionLists"));
        files.actionListsPresent = json.at("actionListsPresent").get<bool>();
        auto ir = formats::base64Decode(json.at("irProto").get<std::string>());
        auto ss = formats::base64Decode(json.at("ssIr").get<std::string>());
        if (!ir || !ss) return makeError(ErrorCode::Format, "invalid project IR data");
        files.irProto = std::move(*ir);
        files.ssIr = std::move(*ss);
        auto document = fromFiles(files, json.at("name").get<std::string>());
        if (!document) return document;
        if (json.contains("nativeBase")) {
            auto bytes = formats::base64Decode(json.at("nativeBase").get<std::string>());
            if (!bytes) return makeError(ErrorCode::Format, "invalid project native base");
            auto base = fromEzHex(*bytes, "base");
            if (!base) return std::unexpected(base.error());
            document->impl_->package = base->impl_->package;
        }
        return document;
    } catch (const std::exception& error) {
        return makeError(ErrorCode::Format, "invalid project: %1", {error.what()});
    }
}

Result<void> ConfigDocument::saveAsProject(const std::filesystem::path& file) {
    auto json = toProjectJson();
    if (!json) return std::unexpected(json.error());
    auto filename = file.filename().u8string();
    std::string projectName(filename.begin(), filename.end());
    if (projectName.ends_with(".harmony.json")) projectName.resize(projectName.size() - 13);
    auto data = Json::parse(*json);
    data["name"] = projectName;
    if (auto saved = detail::writeFileAtomic(file, data.dump(2) + "\n"); !saved) return saved;
    impl_->name = std::move(projectName);
    impl_->projectFile = file;
    impl_->ezhexFile.clear();
    impl_->folder.clear();
    return {};
}

const std::filesystem::path& ConfigDocument::projectFile() const { return impl_->projectFile; }

Result<ConfigDocument> ConfigDocument::activeConfiguration() const {
    for (const auto& activity : model().activities) {
        if (!activity.notSent && !activity.isPowerOff() &&
            !model().notSentDevicesOf(activity).empty()) {
            return makeError(ErrorCode::Format,
                "enabled activity %1 uses a disabled device", {activity.label});
        }
    }
    auto copy = fromXml(toXml(), name());
    if (!copy) return copy;
    if (auto restored = copy->restore(snapshot()); !restored) return std::unexpected(restored.error());
    copy->impl_->actionListsFromSource = impl_->actionListsFromSource;
    for (const auto& activity : model().activities) {
        if (activity.notSent) {
            if (auto removed = copy->removeActivity(activity.id); !removed)
                return std::unexpected(removed.error());
        }
    }
    for (const auto& device : model().devices) {
        if (device.notSent) {
            if (auto removed = copy->removeDevice(device.id); !removed)
                return std::unexpected(removed.error());
        }
    }
    if (auto cleaned = detail::mutate(*copy->impl_, [](pugi::xml_node root) -> Result<void> {
            auto properties = root.child("Properties");
            properties.remove_child(properties.find_child_by_attribute("Property", "name", kTarget));
            return {};
        }); !cleaned) return std::unexpected(cleaned.error());
    return copy;
}
} // namespace harmony
