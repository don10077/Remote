/**
 * @file modelMigrationPackage.cpp
 * @brief X3: сборка пакета целевой модели на основе снимка цели.
 */

#include "harmony/core/modelMigrationPackage.h"

#include "xmlDom.h"

#include "harmony/core/configDocument.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/zipArchive.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteFamily.h"

#include <algorithm>
#include <ctime>
#include <iterator>
#include <string>
#include <string_view>

namespace harmony {

namespace {

using formats::Bytes;

/// Распакованное содержимое обязательной записи архива.
Result<Bytes> requiredContent(const formats::ZipArchive& archive, std::string_view name) {
    const auto* entry = archive.find(std::string(name));
    if (entry == nullptr) {
        return makeError(ErrorCode::Format, "%1: the package has no such file",
                         {std::string(name)});
    }
    return formats::entryContent(*entry);
}

/// Заменяет запись или убирает её, если содержимого нет и @p removeWhenEmpty.
Result<void> put(formats::ZipArchive& archive, const std::string& name,
                 std::span<const std::uint8_t> content, bool removeWhenEmpty) {
    if (content.empty() && removeWhenEmpty) {
        std::erase_if(archive.entries, [&](const formats::ZipEntry& entry) {
            return entry.name == name;
        });
        return {};
    }
    if (formats::ZipEntry* entry = archive.find(name)) {
        return formats::setContent(*entry, content);
    }
    // Новый файл — рядом с остальными файлами userconfig, как их пишет пульт.
    auto position = archive.entries.end();
    for (auto it = archive.entries.begin(); it != archive.entries.end(); ++it) {
        if (it->name.starts_with("userconfig/")) {
            position = std::next(it);
        }
    }
    archive.entries.insert(position,
                           formats::makeEntry(name, 0100775, content, std::time(nullptr)));
    return {};
}

/// Блоки, которые принадлежат целевому пульту, а не переносимым данным:
/// версия файла, пользователь и контроллер этого экземпляра.
bool isRemoteBlock(std::string_view name) {
    return name == "Properties" || name == "User" || name == "Controller";
}

Bytes toBytes(std::string_view text) {
    return {text.begin(), text.end()};
}

/// XML пакета: блоки основы (пользователь и контроллер целевого пульта) плюс
/// пользовательские данные перенесённого документа.
Result<std::string> mergeRemoteBlocks(const std::string& baseXml, const std::string& migratedXml) {
    pugi::xml_document baseDom;
    if (auto loaded = detail::loadDom(baseDom, baseXml); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    pugi::xml_document migratedDom;
    if (auto loaded = detail::loadDom(migratedDom, migratedXml); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }

    pugi::xml_document merged;
    auto root = merged.append_child("Root");
    for (auto child : baseDom.document_element().children()) {
        if (isRemoteBlock(child.name())) {
            root.append_copy(child);
        }
    }
    for (auto child : migratedDom.document_element().children()) {
        if (!isRemoteBlock(child.name())) {
            root.append_copy(child);
        }
    }
    return detail::saveDom(merged);
}

} // namespace

Result<std::vector<std::uint8_t>> buildTargetPackage(std::span<const std::uint8_t> baseEzHex,
                                                     const ConfigDocument& migrated) {
    auto base = formats::parseEzHex(baseEzHex);
    if (!base) {
        return std::unexpected(std::move(base.error()));
    }
    // Основа — снимок именно целевой модели. Без подтверждённой модели в каталоге
    // пакет получил бы identity пульта, о котором программа ничего не знает.
    const RemoteModel* baseModel = catalogModelBySkin(base->identity.skin);
    if (baseModel == nullptr) {
        return makeError(ErrorCode::Unsupported,
                         "the package base names no catalog model (skin %1): "
                         "a snapshot of the target remote is required",
                         {std::to_string(base->identity.skin)});
    }
    if (base->identity.architecture != baseModel->architecture) {
        return makeError(ErrorCode::Unsupported,
                         "the package base contradicts the catalog: skin %1 belongs to "
                         "family %2, the file says %3",
                         {std::to_string(base->identity.skin),
                          std::to_string(baseModel->architecture),
                          std::to_string(base->identity.architecture)});
    }
    if (!migrated.model().property("HarmonyTargetRemote").empty() &&
        normalizedModelId(baseModel->id) != normalizedModelId(migrated.targetRemote())) {
        return makeError(ErrorCode::Unsupported, "the package base is for another remote");
    }
    auto archive = formats::readZip(base->payload);
    if (!archive) {
        return std::unexpected(std::move(archive.error()));
    }

    auto ownBytes = migrated.toEzHex(false);
    if (!ownBytes) {
        return std::unexpected(std::move(ownBytes.error()));
    }
    auto own = formats::parseEzHex(*ownBytes);
    if (!own) {
        return std::unexpected(std::move(own.error()));
    }
    auto ownArchive = formats::readZip(own->payload);
    if (!ownArchive) {
        return std::unexpected(std::move(ownArchive.error()));
    }

    auto xml = requiredContent(*ownArchive, "userconfig/UserConfiguration.xml");
    if (!xml) {
        return std::unexpected(std::move(xml.error()));
    }
    if (xml->empty()) {
        return makeError(ErrorCode::Format,
                         "the migrated document has an empty UserConfiguration.xml");
    }

    // У Device Sequence последовательности обязательны; если их нет, запись основы
    // удаляется, а не остаётся рядом с чужими командами.
    Bytes ssIr;
    if (const formats::ZipEntry* entry = ownArchive->find("userconfig/SsIr.bin")) {
        auto content = formats::entryContent(*entry);
        if (!content) {
            return std::unexpected(std::move(content.error()));
        }
        ssIr = std::move(*content);
    }

    // Файл должен подходить для прошивки именно целевого пульта: блоки <Properties>,
    // <User> и <Controller> берутся из основы (это данные этого экземпляра), а
    // пользовательские данные — из перенесённого документа.
    auto baseXml = requiredContent(*archive, "userconfig/UserConfiguration.xml");
    if (!baseXml) {
        return std::unexpected(std::move(baseXml.error()));
    }
    const auto merged = mergeRemoteBlocks(std::string(baseXml->begin(), baseXml->end()),
                                          std::string(xml->begin(), xml->end()));
    if (!merged) {
        return std::unexpected(std::move(merged.error()));
    }

    // Хеш относится к новой таблице команд, а не к старым устройствам целевого пульта.
    std::string targetXml = *merged;
    if (irStorageOf(baseModel->architecture) == IrStorage::ProtocolCode) {
        if (const auto* protocols = ownArchive->find("userconfig/IrProto.bin")) {
            const auto data = formats::entryContent(*protocols);
            if (!data) return std::unexpected(data.error());
            pugi::xml_document targetDocument;
            if (auto loaded = detail::loadDom(targetDocument, targetXml); !loaded)
                return std::unexpected(loaded.error());
            auto properties = targetDocument.child("Root").child("Properties");
            if (!properties) properties = targetDocument.child("Root").prepend_child("Properties");
            detail::setProperty(properties, "ProtocolCacheHash", formats::protocolHash(*data));
            targetXml = detail::saveDom(targetDocument);
        }
    }

    if (auto stored = put(*archive, "userconfig/UserConfiguration.xml", toBytes(targetXml), false);
        !stored) {
        return std::unexpected(std::move(stored.error()));
    }
    if (auto stored = put(*archive, "userconfig/SsIr.bin", ssIr, true); !stored) {
        return std::unexpected(std::move(stored.error()));
    }
    // Состав ИК-данных и определений действий выбирается экспортёром семейства цели.
    for (const auto* name : {"userconfig/ActionLists.xml", "userconfig/IrProto.bin"}) {
        Bytes content;
        if (irStorageOf(baseModel->architecture) == IrStorage::ProtocolCode) {
            if (const auto* entry = ownArchive->find(name)) {
                auto data = formats::entryContent(*entry);
                if (!data) return std::unexpected(data.error());
                content = std::move(*data);
            }
        }
        if (auto stored = put(*archive, name, content, true); !stored)
            return std::unexpected(stored.error());
    }

    formats::EzHex result;
    result.header = base->header;
    result.identity = base->identity;
    result.payload = formats::writeZip(*archive);
    return formats::writeEzHex(result);
}

} // namespace harmony
