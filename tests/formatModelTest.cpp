/**
 * @file formatModelTest.cpp
 * @brief P5: читатели форматов открывают документ прямо в модель; формат источника — поле модели.
 *
 * Красное — решения шага: формат живёт в поле `RemoteConfig::sourceFormat`, а не в свойствах
 * файла, и модель документа равна модели, которую дал читатель формата (без служебного свойства
 * `version`, которое писатель файла не хранит). Зелёное — существующие решения: формат и
 * возможности формата не меняются, признак файла переживает сохранение (правило 19).
 *
 * Фикстуры собраны теми же модулями, что проверяются: `minimalEzHex()` — образ,
 * `kHubJson` — файлы хаба, `kConfigXml` — файл формата UserXml.
 */

#include "configFixtures.h"
#include "formatFixtures.h"

#include "harmony/core/configBackend.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/formats/binaryHid.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/hubConfig.h"
#include "harmony/core/formats/projectJson.h"
#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/model/remoteConfig.h"
#include "harmony/core/remoteCatalog.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <string_view>

namespace {

using harmony::ConfigDocument;
using harmony::ConfigFormat;
using harmony::model::Property;
using harmony::model::RemoteConfig;

/// Есть ли свойство в модели. После шага свойства файла — только данные файла: решение о формате
/// живёт в поле модели, поэтому в свойствах его быть не может.
bool hasProperty(const RemoteConfig& model, std::string_view name) {
    return std::ranges::any_of(model.properties, [name](const Property& property) {
        return property.first == name;
    });
}

/// Свойство <Properties> корня, как его пишет сохранённый проект.
std::string withProperty(std::string xml, std::string_view name, std::string_view value) {
    constexpr std::string_view kProperties = "<Properties>";
    const auto at = xml.find(kProperties);
    EXPECT_NE(at, std::string::npos);
    if (at == std::string::npos) {
        return xml;
    }
    xml.insert(at + kProperties.size(),
               "<Property name=\"" + std::string(name) + "\">" + std::string(value) + "</Property>");
    return xml;
}

// Файлы хаба: одно устройство, активность с входом и «Выключить всё».
constexpr std::string_view kHubJson = R"({
  "DeviceList.json": {"DevicesWithFeatures": [
    {"Device": {"Id-": 74521691, "Name": "Smart TV", "Manufacturer": "LG", "Model": "OLED65C4",
                 "DeviceType": 1, "DeviceTypeDisplayName": "Television"},
     "Commands": [
       {"Name": "PowerOn", "KeyCode": "G:Toshiba 32 Bit:(0x20DF3AC5)(Repeat)():3", "TransportType": 1}
      ]}
  ]},
  "ActivityList.json": {"Activities": [
    {"Id-": 42111479, "Name": "Smart TV", "ActivityOrder": 1, "Roles": [
       {"DeviceId-": 74521691, "SelectedInput": {"Id-": 1, "Name": "HDMI 3"},
        "__type": "DisplayActivityRole:#Logitech.Harmony.Services"}]},
    {"Id-": -1, "Name": "PowerOff", "ActivityOrder": 0, "Roles": []}
  ]}
})";

} // namespace

// Решение шага: читатель решает формат и записывает его в модель. Свойство файла — только
// место в файле, поэтому в модели один раз — поле.
TEST(FormatModel, SourceFormatIsAModelFieldNotAFileProperty) {
    const auto hub = harmony::formats::parseHubConfig(kHubJson);
    ASSERT_TRUE(hub) << hub.error().message;
    const auto document = ConfigDocument::fromHub(*hub, "hub");
    ASSERT_TRUE(document) << document.error().message;
    EXPECT_EQ(document->model().sourceFormat, harmony::model::kHubSourceFormat);
    EXPECT_FALSE(hasProperty(document->model(), harmony::formats::kSourceFormatProperty))
        << "значение живёт в модели один раз";

    const auto bytes = harmony::test::minimalEzHex(14, 72);
    const auto image = harmony::formats::parseEzHex(bytes);
    ASSERT_TRUE(image) << image.error().message;
    const auto imported = harmony::formats::importBinaryHid(image->payload);
    ASSERT_TRUE(imported) << imported.error().message;
    EXPECT_EQ(imported->model.sourceFormat, harmony::model::kBinaryHidSourceFormat);

    const auto opened = ConfigDocument::fromEzHex(bytes, "650");
    ASSERT_TRUE(opened) << opened.error().message;
    EXPECT_EQ(opened->model().sourceFormat, harmony::model::kBinaryHidSourceFormat);
    EXPECT_FALSE(hasProperty(opened->model(), harmony::formats::kSourceFormatProperty))
        << "отчёт импорта остаётся свойством, признак формата — нет";

    // Формат, который не помечает себя в данных, — UserXml; нового документа это тоже касается.
    const auto fresh = ConfigDocument::createNew("Тест");
    EXPECT_TRUE(fresh.model().sourceFormat.empty());
    EXPECT_EQ(fresh.backend()->format(), ConfigFormat::UserXml);
    EXPECT_EQ(ConfigFormat::Hub, document->backend()->format());
    EXPECT_EQ(ConfigFormat::BinaryHid, opened->backend()->format());
}

// Документ хаба — та же модель, что дал читатель формата. Имя модели по каталогу (I5) —
// отдельное решение, оно утверждается тестом `ConfigHubDocument.HubTakesItsModelFromTheCatalog`.
TEST(FormatModel, HubDocumentModelIsTheHubReaderModel) {
    const auto hub = harmony::formats::parseHubConfig(kHubJson);
    ASSERT_TRUE(hub) << hub.error().message;
    const auto document = ConfigDocument::fromHub(*hub, "hub");
    ASSERT_TRUE(document) << document.error().message;

    RemoteConfig opened = document->model();
    std::erase_if(opened.properties, [](const Property& property) {
        return property.first == "HarmonyTargetRemote";
    });
    EXPECT_EQ(opened, harmony::formats::toRemoteConfig(*hub))
        << "документ не добавляет данных, которых читатель формата не давал";
}

// Импортированный образ — та же модель, что дал импорт. Решения импорта (отчёт, право записи)
// не меняются.
TEST(FormatModel, BinaryHidDocumentModelIsTheImportModel) {
    const auto bytes = harmony::test::minimalEzHex(14, 72);
    const auto image = harmony::formats::parseEzHex(bytes);
    ASSERT_TRUE(image) << image.error().message;

    const auto* remote = harmony::catalogModelBySkin(image->identity.skin);
    const auto imported = harmony::formats::importBinaryHid(
        image->payload, remote ? remote->id : std::string_view{});
    ASSERT_TRUE(imported) << imported.error().message;

    const auto document = ConfigDocument::fromEzHex(bytes, "650");
    ASSERT_TRUE(document) << document.error().message;
    EXPECT_EQ(document->model(), imported->model);

    // Отчёт импорта — решение импорта, он остаётся при открытии документа.
    EXPECT_EQ(document->importReport().warnings, imported->report.warnings);
}

// Файлы, где формат записан свойством (старые проекты), читаются как раньше: признак берётся
// из файла, но в модели он один раз — поле. Писатель восстанавливает свойство из поля, поэтому
// признак переживает сохранение.
TEST(FormatModel, SavedFilePropertyReadsIntoTheFieldOnce) {
    const auto xml = withProperty(harmony::test::kConfigXml, harmony::formats::kSourceFormatProperty,
                                 harmony::model::kHubSourceFormat);
    const auto model = harmony::formats::parseUserConfiguration(xml);
    ASSERT_TRUE(model) << model.error().message;
    EXPECT_EQ(model->sourceFormat, harmony::model::kHubSourceFormat);
    EXPECT_FALSE(hasProperty(*model, harmony::formats::kSourceFormatProperty));

    const auto reopened = harmony::formats::parseUserConfiguration(
        harmony::formats::writeUserConfiguration(*model));
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->sourceFormat, harmony::model::kHubSourceFormat);
    EXPECT_EQ(*reopened, *model) << "файл сохраняет решение о формате";
}

// Проект в JSON v2 хранит поле, а не свойство: решение о формате переживает сохранение проекта.
TEST(FormatModel, ProjectJsonKeepsTheSourceFormat) {
    const auto hub = harmony::formats::parseHubConfig(kHubJson);
    ASSERT_TRUE(hub) << hub.error().message;
    const auto model = harmony::formats::toRemoteConfig(*hub);

    const auto project = harmony::formats::parseProjectConfig(harmony::formats::writeProjectConfig(model));
    ASSERT_TRUE(project) << project.error().message;
    EXPECT_EQ(project->sourceFormat, harmony::model::kHubSourceFormat);
    EXPECT_EQ(*project, model);
}
