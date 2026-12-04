/**
 * @file projectSaveTest.cpp
 * @brief P6: «Сохранить» — проект JSON v2 с моделью; родный файл пишется только если у формата
 *        есть писатель.
 *
 * Красное — решения шага: файл проекта хранит модель (v2), а не дерево XML-узлов; у формата
 * импорта писателя нет, и программа называет формат и целевую модель (правило 18). Зелёное —
 * прежние решения: старый проект v1 и старая папка открываются, файл на диске не перезаписывается
 * (Q13), возможности формата (B1) не меняются. Ожидания следуют из фикстур, собранных в коде
 * (правило 19).
 */

#include "configFixtures.h"
#include "formatFixtures.h"

#include "harmony/core/configBackend.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/formats/hubConfig.h"

#include <gtest/gtest.h>

#include <fstream>
#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace {

using harmony::ConfigDocument;
using harmony::ErrorCode;

// Старый файл пользователя — проект v1: дерево XML-узлов.
constexpr std::string_view kOldProjectJson = R"({
  "format": "harmony-project", "version": 1, "name": "old",
  "configuration": [{"type": 2, "name": "Root", "value": "", "attributes": [], "children": [
    {"type": 2, "name": "Properties", "value": "", "attributes": [], "children": [
      {"type": 2, "name": "Property", "value": "1.0", "attributes": [["name", "version"]],
       "children": []}]}]}],
  "actionLists": [], "actionListsPresent": false, "irProto": "", "ssIr": ""
})";

// Конфигурация хаба: одно устройство и «Выключить всё».
constexpr std::string_view kHubJson = R"({
  "DeviceList.json": {"DevicesWithFeatures": [
    {"Device": {"Id-": 74521691, "Name": "Smart TV", "Manufacturer": "LG", "Model": "OLED65C4"}}
  ]},
  "ActivityList.json": {"Activities": [{"Id-": -1, "Name": "PowerOff", "ActivityOrder": 0, "Roles": []}]}
})";

std::string readText(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

} // namespace

// Решение шага: файл проекта хранит модель, а не дерево XML-узлов; круг читается без потерь модели.
TEST(ProjectSave, ProjectFileStoresTheModelNotTheXmlTree) {
    const auto document = harmony::test::configFixture();
    const auto json = document.toProjectJson();
    ASSERT_TRUE(json) << json.error().message;

    const auto root = nlohmann::json::parse(*json);
    EXPECT_EQ(root["version"], 2) << "файл проекта — v2";
    EXPECT_TRUE(root["config"].is_object()) << "в проекте есть модель, а не дерево узлов";

    const auto reopened = ConfigDocument::fromProjectJson(*json);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->model(), document.model()) << "модель переживает сохранение проекта";
    EXPECT_EQ(reopened->name(), document.name());

    // Данные вне модели (ActionLists.xml и таблицы ИК) остаются частью проекта.
    const auto before = document.documentFiles();
    const auto after = reopened->documentFiles();
    ASSERT_TRUE(before) << before.error().message;
    ASSERT_TRUE(after) << after.error().message;
    EXPECT_EQ(after->actionListsPresent, before->actionListsPresent);
    EXPECT_EQ(after->irProto, before->irProto);
}

// Старый проект пользователя читается всегда (риск P6): v1 понятен и даёт ту же модель.
TEST(ProjectSave, OldProjectJsonStillOpens) {
    const auto reopened = ConfigDocument::fromProjectJson(kOldProjectJson);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->model().property("version"), "1.0");
    EXPECT_EQ(reopened->backend()->format(), harmony::ConfigFormat::UserXml);
}

// Q13: старый файл на диске не перезаписывается — «Сохранить» пишет JSON рядом с ним.
TEST(ProjectSave, SavingAnOldFolderWritesJsonAndKeepsTheSourceFile) {
    harmony::test::ConfigFixtureFolder folder;
    auto document = ConfigDocument::open(folder.path());
    ASSERT_TRUE(document) << document.error().message;

    const auto project = folder.path() / "project.harmony.json";
    const auto saved = document->saveAsProject(project);
    ASSERT_TRUE(saved) << saved.error().message;

    EXPECT_EQ(readText(folder.path() / "UserConfiguration.xml"), harmony::test::kConfigXml)
        << "старый файл перезаписан";
    EXPECT_EQ(document->projectFile(), project);
    EXPECT_EQ(document->location(), project) << "местом документа стал JSON, старый файл остался на диске";

    const auto reopened = ConfigDocument::open(project);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->model().devices.size(), document->model().devices.size())
        << "открыть JSON — та же модель";
}

// «Сохранить» у документа из старой папки — «Сохранить как» JSON: ядро не знает путь,
// поэтому отказывает, а UI выбирает файл проекта. Старый файл при этом не перезаписывается.
TEST(ProjectSave, OpenOldFolderSaveActsAsSaveAsJson) {
    harmony::test::ConfigFixtureFolder folder;
    auto document = ConfigDocument::open(folder.path());
    ASSERT_TRUE(document) << document.error().message;

    const auto saved = document->save();
    ASSERT_FALSE(saved) << "старый файл не может перезаписываться «Сохранить»";
    EXPECT_EQ(saved.error().code, ErrorCode::Unsupported);
    EXPECT_NE(saved.error().message.find("Save as"), std::string::npos)
        << "программа просит сохранить как JSON";

    const auto project = folder.path() / "project.harmony.json";
    ASSERT_TRUE(document->saveAsProject(project));
    EXPECT_EQ(readText(folder.path() / "UserConfiguration.xml"), harmony::test::kConfigXml);

    const auto reopened = ConfigDocument::open(project);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->model().devices.size(), document->model().devices.size());
}

// Писатель родного файла — свойство формата, список форматов в UI нет (правило 6).
TEST(ProjectSave, NativeFileIsWrittenOnlyWhenTheFormatHasAWriter) {
    const auto hub = harmony::formats::parseHubConfig(kHubJson);
    ASSERT_TRUE(hub) << hub.error().message;
    const auto hubDocument = ConfigDocument::fromHub(*hub, "hub");
    ASSERT_TRUE(hubDocument) << hubDocument.error().message;
    EXPECT_TRUE(hubDocument->backend()->capabilities().nativeWriter)
        << "папка или .EZHex хаба пишется";

    const auto xmlDocument = harmony::test::configFixture();
    EXPECT_TRUE(xmlDocument.backend()->capabilities().nativeWriter);

    auto imported = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 72), "650");
    ASSERT_TRUE(imported) << imported.error().message;
    const harmony::BackendCapabilities caps = imported->backend()->capabilities();
    EXPECT_FALSE(caps.nativeWriter) << "писателя двоичного образа ещё нет (R4)";
    EXPECT_TRUE(caps.nativeIsSourceImage) << "родный файл — копия исходного образа (B3)";

    // Причина называется: формат и целевая модель (правило 18), и где живут правки.
    const auto bytes = imported->toEzHex(true);
    ASSERT_FALSE(bytes) << "без писателя родный файл не пишется";
    EXPECT_EQ(bytes.error().code, ErrorCode::Unsupported);
    EXPECT_NE(bytes.error().message.find(imported->targetRemote()), std::string::npos)
        << "названа целевая модель";
    EXPECT_NE(bytes.error().message.find("BinaryHid"), std::string::npos) << "назван формат";
    EXPECT_NE(bytes.error().message.find("JSON"), std::string::npos) << "сказано, где правки";
}

// Два файла: проект JSON остаётся полным, родный файл пишется только когда писатель есть.
TEST(ProjectSave, SavedProjectWritesNativeFileWhenTheFormatHasAWriter) {
    harmony::test::ConfigFixtureFolder folder;
    auto document = ConfigDocument::open(folder.path());
    ASSERT_TRUE(document) << document.error().message;

    const auto project = folder.path() / "project.harmony.json";
    const auto saved = document->saveAsProject(project);
    ASSERT_TRUE(saved) << saved.error().message;

    const auto native = folder.path() / "project.EZHex";
    EXPECT_TRUE(std::filesystem::exists(native)) << "UserXml-писатель есть, родный файл пишется";

    const auto openedProject = ConfigDocument::open(project);
    const auto openedNative = ConfigDocument::open(native);
    ASSERT_TRUE(openedProject) << openedProject.error().message;
    ASSERT_TRUE(openedNative) << openedNative.error().message;
    EXPECT_EQ(openedProject->model(), openedNative->model())
        << "оба файла открываются в одну и ту же модель";

    // Без писателя родный файл не создаётся; проект остаётся тем, что отредактировано.
    harmony::test::TempFolder temp("no-native-writer");
    auto imported = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 72), "650");
    ASSERT_TRUE(imported) << imported.error().message;
    const auto binaryProject = temp.path() / "binary.harmony.json";
    ASSERT_TRUE(imported->saveAsProject(binaryProject)) << "проект без родного писателя сохраняется";
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "binary.EZHex"))
        << "родный файл пишется только при наличии писателя формата";
}

// Решение P8: на диске лежат две конфигурации. Проект — для программы, со всеми элементами,
// включая отключённые. Родный файл — в формате пульта и только с тем, что на пульт уходит.
TEST(ProjectSave, DisabledElementsStayInTheProjectAndLeaveTheNativeFile) {
    harmony::test::ConfigFixtureFolder folder;
    auto document = ConfigDocument::open(folder.path());
    ASSERT_TRUE(document) << document.error().message;

    ASSERT_TRUE(document->setDeviceNotSent(harmony::test::kPlayerId, true));
    ASSERT_TRUE(document->setActivityNotSent(harmony::test::kDvdActivityId, true));

    const auto project = folder.path() / "two-configs.harmony.json";
    ASSERT_TRUE(document->saveAsProject(project)) << "проект сохраняется";

    const auto native = folder.path() / "two-configs.EZHex";
    ASSERT_TRUE(std::filesystem::exists(native)) << "родный файл пишется";

    auto program = ConfigDocument::open(project);
    ASSERT_TRUE(program) << program.error().message;
    const auto* disabledDevice = program->model().findDevice(harmony::test::kPlayerId);
    ASSERT_NE(disabledDevice, nullptr) << "отключённое устройство остаётся в конфигурации программы";
    EXPECT_TRUE(disabledDevice->notSent);
    const auto* disabledActivity = program->model().findActivity(harmony::test::kDvdActivityId);
    ASSERT_NE(disabledActivity, nullptr) << "отключённая активность остаётся в конфигурации программы";
    EXPECT_TRUE(disabledActivity->notSent);

    auto remote = ConfigDocument::open(native);
    ASSERT_TRUE(remote) << remote.error().message;
    EXPECT_EQ(remote->model().findDevice(harmony::test::kPlayerId), nullptr)
        << "в конфигурации пульта отключённого устройства нет";
    EXPECT_EQ(remote->model().findActivity(harmony::test::kDvdActivityId), nullptr)
        << "в конфигурации пульта отключённой активности нет";
    EXPECT_EQ(remote->toXml().find(harmony::model::kNotSentMarker), std::string::npos)
        << "в конфигурации пульта нет пометок программы";

    const std::string projectText = readText(project);
    EXPECT_NE(projectText.find(harmony::test::kPlayerId), std::string::npos)
        << "проект хранит отключённое устройство";
    EXPECT_NE(projectText.find("notSent"), std::string::npos)
        << "проект хранит пометку «не отправлять»";
}
