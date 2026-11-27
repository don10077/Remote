/**
 * @file modelMigrationPackageTest.cpp
 * @brief X3: пакет целевой модели на основе снимка цели.
 *
 * Тесты утверждают, что основа даёт платформенное состояние и identity, а
 * пользовательские данные берутся из переносимого документа. Исходные байты при
 * сборке не изменяются.
 */

#include "harmony/core/configDocument.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/formats/zipArchive.h"
#include "harmony/core/modelMigrationPackage.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using harmony::formats::Bytes;

Bytes bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

Bytes ssIrOf(const harmony::ir::IrSignal& signal) {
    harmony::formats::SsirSequences table;
    table.devices.push_back({harmony::formats::sequenceFromSignal(signal)});
    const auto bytes = harmony::formats::buildSsirSequences(table);
    EXPECT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    return bytes ? *bytes : Bytes{};
}

/// Снимок пульта как файл .EZHex: заголовок с identity и ZIP с файлами.
Bytes packet(const harmony::formats::RemoteIdentity& identity,
             const harmony::formats::ZipArchive& archive) {
    harmony::formats::EzHex file;
    file.identity = identity;
    file.payload = harmony::formats::writeZip(archive);
    const auto bytes = harmony::formats::writeEzHex(file);
    EXPECT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    return bytes ? *bytes : Bytes{};
}

harmony::formats::ZipArchive readArchive(const Bytes& bytes) {
    const auto container = harmony::formats::parseEzHex(bytes);
    EXPECT_TRUE(container) << (container ? "" : container.error().message);
    if (!container) {
        return {};
    }
    const auto archive = harmony::formats::readZip(container->payload);
    EXPECT_TRUE(archive) << (archive ? "" : archive.error().message);
    return archive ? *archive : harmony::formats::ZipArchive{};
}

std::string textOf(const harmony::formats::ZipArchive& archive, std::string_view name) {
    const auto* entry = archive.find(std::string(name));
    if (entry == nullptr) {
        return {};
    }
    const auto content = harmony::formats::entryContent(*entry);
    return content ? std::string(content->begin(), content->end()) : std::string();
}

Bytes contentOf(const harmony::formats::ZipArchive& archive, std::string_view name) {
    const auto* entry = archive.find(std::string(name));
    if (entry == nullptr) {
        return {};
    }
    const auto content = harmony::formats::entryContent(*entry);
    return content ? *content : Bytes{};
}

/// Снимок цели: пользовательские данные «старого» пульта и платформенные файлы.
Bytes basePacket(int skin = 63, int architecture = 11) {
    constexpr std::int64_t kTime = 1'700'000'000;
    harmony::formats::ZipArchive archive;
    const auto add = [&](const std::string& name, const Bytes& content) {
        archive.entries.push_back(harmony::formats::makeEntry(name, 0100775, content, kTime));
    };
    add("userconfig/UserConfiguration.xml",
        bytesOf("<Root><Properties><Property name=\"version\">1.0</Property></Properties>"
                "<User><Id>777</Id><Properties><Property name=\"LocaleId\">rus</Property></Properties>"
                "</User><Controller><Id>0</Id><Type>Device Sequence</Type>"
                "<Presentation><Label>Target</Label></Presentation></Controller>"
                "<Device><Id>1</Id><Presentation><Label>BaseOnly</Label></Presentation></Device>"
                "</Root>"));
    add("userconfig/SsIr.bin", ssIrOf(harmony::ir::IrSignal{38000, {9000, -4500}}));
    add("userconfig/SsRf.bin", {5, 6, 7});
    add("platformconfig/system_volume.dat", {8});
    add(".version", bytesOf("0x04 0x00 0x00 0x00\r\n"));
    return packet({architecture, skin}, archive);
}

/// Перенесённый документ: другие устройства и другая запись SsIr, без подсказки модели.
std::string migratedXml() {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<Root><Properties><Property name=\"version\">1.0</Property></Properties>"
           "<Controller><Id>0</Id><Type>Device Sequence</Type>"
           "<Presentation><Label>1100</Label></Presentation></Controller>"
           "<Device><Id>900</Id><Type>Television</Type><Manufacturer>Test</Manufacturer>"
           "<Model>Set</Model><Presentation><Label>Migrated</Label></Presentation>"
           "<Commands><Command><Name>Power</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>0</DeviceIndex><SequenceIndex>0</SequenceIndex></Press>"
           "<Hold><DeviceIndex>0</DeviceIndex><SequenceIndex>0</SequenceIndex></Hold>"
           "</Data></Command></Commands></Device></Root>";
}

std::optional<harmony::ConfigDocument> migratedDocument() {
    harmony::ConfigDocument::Files files;
    files.userConfiguration = migratedXml();
    files.actionLists = "<Root/>";
    files.actionListsPresent = true;
    files.irProto = {1, 2, 3};
    files.ssIr = ssIrOf(harmony::ir::IrSignal{38000, {8800, -4400, 560, -1690}});
    auto document = harmony::ConfigDocument::fromFiles(files, "900");
    if (!document) {
        ADD_FAILURE() << document.error().message;
        return std::nullopt;
    }
    return std::move(*document);
}

} // namespace

// Пакет определяется как пульт цели по заголовку и содержимому: подсказки модели нет,
// а пользовательские данные — из перенесённого документа, не из прежнего конфига цели.
TEST(ModelMigrationPackage, IdentifiesTargetFromPayloadAndHeader) {
    auto migrated = migratedDocument();
    ASSERT_TRUE(migrated);
    const auto result = harmony::buildTargetPackage(basePacket(), *migrated);
    ASSERT_TRUE(result) << result.error().message;

    const auto container = harmony::formats::parseEzHex(*result);
    ASSERT_TRUE(container) << container.error().message;
    EXPECT_EQ(container->identity.architecture, 11);
    EXPECT_EQ(container->identity.skin, 63);

    auto reopened = harmony::ConfigDocument::fromEzHex(*result, "result");
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->targetRemote(), "1100");
    ASSERT_EQ(reopened->model().devices.size(), 1U);
    EXPECT_EQ(reopened->model().devices[0].label, "Migrated");
}

// Сборка только читает перенесённый документ: его XML остаётся прежним.
TEST(ModelMigrationPackage, KeepsOriginalSourceUnchanged) {
    auto migrated = migratedDocument();
    ASSERT_TRUE(migrated);
    const std::string before = migrated->toXml();

    const auto result = harmony::buildTargetPackage(basePacket(), *migrated);
    ASSERT_TRUE(result) << result.error().message;

    EXPECT_EQ(migrated->toXml(), before);
}

// Платформенное и RF-состояние — из основы; файлы исходного формата не переносятся.
TEST(ModelMigrationPackage, DoesNotCopySourcePlatformOrRfState) {
    auto migrated = migratedDocument();
    ASSERT_TRUE(migrated);
    const auto own = migrated->toEzHex(false);
    ASSERT_TRUE(own) << own.error().message;
    const auto ownArchive = readArchive(*own);

    const auto result = harmony::buildTargetPackage(basePacket(), *migrated);
    ASSERT_TRUE(result) << result.error().message;
    const auto archive = readArchive(*result);

    EXPECT_EQ(contentOf(archive, "userconfig/SsRf.bin"), (Bytes{5, 6, 7}))
        << "RF-состояние цели осталось";
    EXPECT_EQ(contentOf(archive, "platformconfig/system_volume.dat"), (Bytes{8}))
        << "настройка экземпляра цели осталась";
    EXPECT_EQ(contentOf(archive, "userconfig/SsIr.bin"),
              contentOf(ownArchive, "userconfig/SsIr.bin"))
        << "последовательности — из перенесённого документа";
    EXPECT_EQ(archive.find("userconfig/ActionLists.xml"), nullptr)
        << "файл исходного формата в пакет не попал";
    EXPECT_EQ(archive.find("userconfig/IrProto.bin"), nullptr)
        << "таблицы протоколов у Device Sequence нет";
    EXPECT_EQ(textOf(archive, "userconfig/UserConfiguration.xml").find("BaseOnly"),
              std::string::npos)
        << "прежние пользовательские данные цели не добавились";
}

// Блоки <Properties>, <User> и <Controller> принадлежат целевому пульту: файл должен
// подходить для прошивки именно этого пульта, поэтому они берутся из основы, а не из
// переносимого документа (решение владельца 27.11). Пользовательские данные — устройства,
// активности и определения — из перенесённого документа.
TEST(ModelMigrationPackage, KeepsRemoteBlocksOfTheTargetBase) {
    auto migrated = migratedDocument();
    ASSERT_TRUE(migrated);

    const auto result = harmony::buildTargetPackage(basePacket(), *migrated);
    ASSERT_TRUE(result) << result.error().message;
    const std::string xml = textOf(readArchive(*result), "userconfig/UserConfiguration.xml");

    EXPECT_NE(xml.find("<User><Id>777</Id>"), std::string::npos)
        << "пользователь целевого пульта должен остаться";
    EXPECT_NE(xml.find("<Controller><Id>0</Id><Type>Device Sequence</Type>"), std::string::npos)
        << "контроллер целевого пульта должен остаться";
    EXPECT_NE(xml.find("<Device><Id>900</Id>"), std::string::npos)
        << "устройства — из перенесённого документа";
    EXPECT_EQ(xml.find("BaseOnly"), std::string::npos)
        << "прежние пользовательские данные цели не добавились";
}

// Основа без подтверждённой модели не годится: иначе пакет получил бы identity
// пульта, которого нет в каталоге, и проверка цели стала бы догадкой.
TEST(ModelMigrationPackage, RefusesBaseWithUnknownModel) {
    auto migrated = migratedDocument();
    ASSERT_TRUE(migrated);

    const auto result = harmony::buildTargetPackage(basePacket(999), *migrated);
    ASSERT_FALSE(result) << "основа с неизвестным skin принята";
    EXPECT_NE(result.error().message.find("999"), std::string::npos)
        << result.error().message;
}

// Семейство в заголовке основы обязано совпадать с каталогом: skin 63 — это 1100
// (семейство 11), а не 900 (семейство 15).
TEST(ModelMigrationPackage, RefusesBaseWhoseFamilyContradictsTheCatalog) {
    auto migrated = migratedDocument();
    ASSERT_TRUE(migrated);

    const auto result = harmony::buildTargetPackage(basePacket(63, 15), *migrated);
    ASSERT_FALSE(result) << "противоречие семейства и skin принято";
    EXPECT_NE(result.error().message.find("15"), std::string::npos)
        << result.error().message;
}
