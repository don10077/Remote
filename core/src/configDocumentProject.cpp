/** @file configDocumentProject.cpp
 * @brief Полный проект и независимая подготовка включённой конфигурации.
 */
#include "configDocumentImpl.h"
#include "formats/projectJsonV1.h"
#include "actionLists.h"
#include "harmony/core/formats/digest.h"
#include "harmony/core/formats/projectJson.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteProfile.h"
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace harmony {
namespace {
using Json = nlohmann::json;
using TableParser = Result<formats::IrTable> (*)(std::span<const std::uint8_t>);
constexpr auto kTarget = "HarmonyExportTargetRemote";

// JSON v1 — это представление XML-узлов: его reader остаётся, потому что старые файлы
// пользователей открываются всегда (риск P6). Разбор живёт в formats/projectJsonV1,
// чтобы документ не зависел от pugixml. v2 хранит модель и текст файла как строку.

detail::TableFile tableOf(const formats::Bytes& bytes, TableParser parse) {
    detail::TableFile table;
    table.present = true;
    if (auto parsed = parse(bytes)) {
        table.table = std::move(*parsed);
    } else {
        table.raw = bytes;
        table.error = parsed.error();
    }
    return table;
}

detail::IrData irDataOf(const formats::Bytes& irProto, const formats::Bytes& ssIr) {
    detail::IrData ir;
    if (!irProto.empty()) ir.irProto = tableOf(irProto, &formats::parseIrProto);
    if (!ssIr.empty()) {
        ir.ssIr = tableOf(ssIr, &formats::parseSsIr);
        ir.sequences.present = true;
        if (auto parsed = formats::parseSsirSequences(ssIr)) {
            ir.sequences.table = std::move(*parsed);
        } else {
            ir.sequences.raw = ssIr;
            ir.sequences.error = parsed.error();
        }
    }
    return ir;
}

std::string projectNameOf(const std::filesystem::path& file) {
    auto filename = file.filename().u8string();
    std::string name(filename.begin(), filename.end());
    if (name.ends_with(".harmony.json")) name.resize(name.size() - 13);
    return name;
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
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& config) -> Result<void> {
        auto found = std::ranges::find(config.properties, std::string(kTarget), &model::Property::first);
        if (found != config.properties.end()) {
            found->second = id;
        } else {
            config.properties.emplace_back(kTarget, id);
        }
        return {};
    });
}

Result<std::string> ConfigDocument::toProjectJson() const {
    auto files = documentFiles();
    if (!files) return std::unexpected(files.error());
    Json configJson = Json::parse(formats::writeProjectConfig(model()));
    Json project{{"format", "harmony-project"}, {"version", 2}, {"name", name()},
                 {"config", std::move(configJson)}, {"actionLists", files->actionLists},
                 {"actionListsPresent", files->actionListsPresent},
                 {"embeddedActionLists", impl_->embeddedActionLists},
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
        if (json.at("format") != "harmony-project")
            return makeError(ErrorCode::Unsupported, "unsupported project format or version");
        const int version = json.at("version").get<int>();
        if (version != 1 && version != 2)
            return makeError(ErrorCode::Unsupported, "unsupported project format or version");

        auto actionListsText = [](const Json& value) {
            return value.is_string() ? value.get<std::string>()
                                     : formats::projectV1Xml(value);
        };
        auto nativeBase = [](const Json& project) -> std::optional<formats::Bytes> {
            if (!project.contains("nativeBase")) return std::nullopt;
            return formats::base64Decode(project.at("nativeBase").get<std::string>());
        };

        auto irProto = formats::base64Decode(json.at("irProto").get<std::string>());
        auto ssIr = formats::base64Decode(json.at("ssIr").get<std::string>());
        if (!irProto || !ssIr) return makeError(ErrorCode::Format, "invalid project IR data");

        if (version == 1) {
            Files files;
            files.userConfiguration = formats::projectV1Xml(json.at("configuration"));
            files.actionLists = actionListsText(json.at("actionLists"));
            files.actionListsPresent = json.at("actionListsPresent").get<bool>();
            files.irProto = std::move(*irProto);
            files.ssIr = std::move(*ssIr);

            auto document = fromFiles(files, json.at("name").get<std::string>());
            if (!document) return document;
            if (auto base = nativeBase(json)) {
                if (!base) return makeError(ErrorCode::Format, "invalid project native base");
                auto source = fromEzHex(*base, "base");
                if (!source) return std::unexpected(source.error());
                document->impl_->package = source->impl_->package;
            }
            return document;
        }

        const auto& configJson = json.at("config");
        if (!configJson.is_object())
            return makeError(ErrorCode::Format, "project config must be an object");
        auto parsed = formats::parseProjectConfig(configJson.dump());
        if (!parsed) return std::unexpected(parsed.error());

        auto document = fromModel(std::move(*parsed), json.at("name").get<std::string>());
        if (!document) return document;
        Impl& impl = *document->impl_;
        impl.actionLists = actionListsText(json.at("actionLists"));
        impl.actionListsFromSource = json.at("actionListsPresent").get<bool>();
        impl.embeddedActionLists = json.value("embeddedActionLists", std::string());
        impl.ir = std::make_shared<const detail::IrData>(irDataOf(*irProto, *ssIr));
        if (auto base = nativeBase(json)) {
            if (!base) return makeError(ErrorCode::Format, "invalid project native base");
            auto source = fromEzHex(*base, "base");
            if (!source) return std::unexpected(source.error());
            impl.package = source->impl_->package;
        }
        return document;
    } catch (const std::exception& error) {
        return makeError(ErrorCode::Format, "invalid project: %1", {error.what()});
    }
}

Result<void> ConfigDocument::saveAsProject(const std::filesystem::path& file) {
    auto json = toProjectJson();
    if (!json) return std::unexpected(json.error());

    auto data = Json::parse(*json);
    auto projectName = projectNameOf(file);
    data["name"] = projectName;
    if (auto saved = detail::writeFileAtomic(file, data.dump(2) + "\n"); !saved) return saved;

    impl_->name = std::move(projectName);
    impl_->projectFile = file;
    impl_->ezhexFile.clear();
    impl_->folder.clear();

    // Родный файл — решение писателя формата (P6). У BinaryHid его нет: родный файл остаётся
    // исходным образом, а отредактированное живёт только в проекте JSON.
    if (!backend()->capabilities().nativeWriter) return {};

    auto active = activeConfiguration();
    if (!active) return {};
    auto bytes = active->toEzHex(false);
    if (!bytes) return {};

    const std::u8string nativeName(impl_->name.begin(), impl_->name.end());
    const auto native = file.parent_path() / (nativeName + u8".EZHex");
    return detail::writeFileAtomic(native,
        std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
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
    if (auto cleaned = detail::mutateModel(*copy->impl_, [](model::RemoteConfig& config) -> Result<void> {
            std::erase_if(config.properties, [](const model::Property& property) {
                return property.first == kTarget;
            });
            return {};
        }); !cleaned) return std::unexpected(cleaned.error());
    return copy;
}
} // namespace harmony
