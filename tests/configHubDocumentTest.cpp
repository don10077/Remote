/**
 * @file configHubDocumentTest.cpp
 * @brief Документ конфигурации Harmony Hub (правка без записи на пульт) и нейтральный вид ConfigBackend.
 */

#include "harmony/core/configDocument.h"
#include "harmony/core/activityDraft.h"
#include "harmony/core/configCheck.h"
#include "harmony/core/formats/hubConfig.h"
#include "harmony/core/ir/irSignal.h"
#include "harmony/core/modelKeys.h"

#include "formatFixtures.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

using harmony::ConfigDocument;
using harmony::ConfigFormat;
using harmony::ErrorCode;

namespace {

// Конфигурация реального пульта — встроенный пример приложения (tests/data/userconfig перенесён туда).
const std::filesystem::path kSampleDir = std::filesystem::path(HARMONY_SOURCE_DIR) / "app" / "resources" / "demo";

/// Родные файлы ресурсов хаба: одно устройство, активность и «Выключить всё».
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

/// Временная папка теста, удаляется в конце.
class TempDir {
public:
    TempDir() : path_(std::filesystem::temp_directory_path() /
                      ("harmony-hub-test-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))) {
        std::filesystem::remove_all(path_);
        std::filesystem::create_directories(path_);
    }
    ~TempDir() { std::filesystem::remove_all(path_); }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

/// Записывает текст в файл и возвращает путь.
std::filesystem::path writeText(const std::filesystem::path& file, std::string_view text) {
    std::ofstream(file, std::ios::binary) << text;
    return file;
}

} // namespace

TEST(ConfigHubDocument, OpensHubFileAsEditableDocument) {
    const TempDir temp;
    const auto file = writeText(temp.path() / "Мой хаб.json", kHubJson);

    const auto document = ConfigDocument::open(file);
    ASSERT_TRUE(document) << document.error().message;

    const auto backend = document->backend();
    EXPECT_EQ(backend->format(), ConfigFormat::Hub);
    EXPECT_FALSE(backend->canWriteToRemote());
    EXPECT_EQ(document->name(), "Мой хаб");
    ASSERT_EQ(document->model().devices.size(), 1U);
    EXPECT_EQ(document->model().devices[0].displayName(), "Smart TV");
    EXPECT_EQ(document->model().userActivityCount(), 1U);
    EXPECT_EQ(document->model().commandCount(), 1U);
}

TEST(ConfigHubDocument, OpensHubFileWithByteOrderMark) {
    const TempDir temp;
    const auto file = writeText(temp.path() / "hub.json", std::string("\xEF\xBB\xBF") + std::string(kHubJson));

    const auto document = ConfigDocument::open(file);
    ASSERT_TRUE(document) << document.error().message;
    EXPECT_EQ(document->backend()->format(), ConfigFormat::Hub);
}

TEST(ConfigHubDocument, BrokenJsonIsReportedWithFileName) {
    const TempDir temp;
    const auto file = writeText(temp.path() / "broken.json", R"({"nothing":"useful"})");

    const auto document = ConfigDocument::open(file);
    ASSERT_FALSE(document);
    EXPECT_EQ(document.error().code, ErrorCode::Format);
    EXPECT_NE(document.error().message.find("broken.json"), std::string::npos) << document.error().message;
}

namespace {

ConfigDocument hubDocument() {
    auto document = ConfigDocument::fromHub(*harmony::formats::parseHubConfig(kHubJson), "hub");
    EXPECT_TRUE(document) << document.error().message;
    return std::move(*document);
}

} // namespace

TEST(ConfigHubDocument, HubModelSurvivesConversionToXml) {
    const auto document = hubDocument();

    const auto& device = document.model().devices.at(0);
    EXPECT_EQ(device.id, "74521691");
    EXPECT_EQ(device.manufacturer, "LG");
    ASSERT_EQ(device.commands.size(), 1U);
    EXPECT_EQ(device.commands[0].name, "PowerOn");
    EXPECT_EQ(device.commands[0].transport, harmony::model::Transport::Ir); // TransportType 1
    EXPECT_FALSE(device.commands[0].native.empty());
    EXPECT_FALSE(device.commands[0].protocolName.empty());
    const auto activity = document.model().activities.at(0);
    ASSERT_EQ(activity.roles.size(), 1U);
    EXPECT_EQ(activity.roles[0].deviceId, "74521691");
}

/// Синтетический MapList.json в форме, описанной в harmony-hub-control: две раскладки одной
/// активности (у пульта с экраном и у «Smart Control»), аппаратные и экранные кнопки.
constexpr std::string_view kMapListJson = R"({
  "DeviceList.json": {"DevicesWithFeatures": [
    {"Device": {"Id-": 74521691, "Name": "Smart TV", "Manufacturer": "LG", "Model": "OLED65C4"},
     "Commands": [{"Name": "PowerOn"}, {"Name": "VolumeUp"}, {"Name": "Home"}]}
  ]},
  "ActivityList.json": {"Activities": [
    {"Id-": 101, "Name": "Watch TV", "ActivityOrder": 1, "Roles": []}
  ]},
  "MapList.json": {"ButtonMaps": [
    {"ButtonMapIdentifier": "16414Activity101", "ActivityId-": 101, "Buttons": [
      {"__type": "HardRemoteButton", "ButtonKey": "Menu",
       "ButtonAction": {"__type": "ButtonCommandAction", "DeviceId-": 74521691, "CommandName": "Home"}}
    ]},
    {"ButtonMapIdentifier": "16422Activity101", "ActivityId-": 101, "Buttons": [
      {"__type": "HardRemoteButton", "ButtonKey": "VolumeUp",
       "ButtonAction": {"__type": "ButtonCommandAction", "DeviceId-": 74521691, "CommandName": "VolumeUp"},
       "ButtonLongPressAction": {"__type": "ButtonCommandAction", "DeviceId-": 74521691, "CommandName": "Home"}},
      {"__type": "HardRemoteButton", "ButtonKey": "Red",
       "ButtonAction": {"__type": "ButtonSequenceAction", "SequenceId": 900001}},
      {"__type": "SoftRemoteButton", "TextOnRemote": "Power",
       "ButtonAction": {"__type": "ButtonCommandAction", "DeviceId-": 74521691, "CommandName": "PowerOn"}}
    ]},
    {"ButtonMapIdentifier": "16422Root", "Buttons": [
      {"__type": "HardRemoteButton", "ButtonKey": "WatchTVActivity",
       "ButtonAction": {"__type": "ButtonActivityAction", "ActivityId-": 101}}
    ]}
  ]}
})";

TEST(ConfigHubDocument, ParsesMapListButtons) {
    const auto hub = harmony::formats::parseHubConfig(kMapListJson);
    ASSERT_TRUE(hub) << hub.error().message;
    ASSERT_EQ(hub->buttonMaps.size(), 3U);

    const auto& map = hub->buttonMaps.at(1);
    EXPECT_EQ(map.identifier, "16422Activity101");
    EXPECT_EQ(map.activityId, "101");
    EXPECT_EQ(map.skipped, 1); // последовательность «Red»
    ASSERT_EQ(map.buttons.size(), 3U); // нажатие и долгое нажатие VolumeUp, экранная «Power»
    EXPECT_EQ(map.buttons[0].key, "VolumeUp");
    EXPECT_FALSE(map.buttons[0].longPress);
    EXPECT_TRUE(map.buttons[1].longPress);
    EXPECT_EQ(map.buttons[2].label, "Power");
    EXPECT_TRUE(hub->buttonMaps.at(2).activityId.empty());
    EXPECT_EQ(hub->buttonMaps.at(2).skipped, 1); // действие-активность не переносится
}

TEST(ConfigHubDocument, ActivityButtonsComeFromTheRichestMap) {
    const auto hub = harmony::formats::parseHubConfig(kMapListJson);
    ASSERT_TRUE(hub) << hub.error().message;
    auto document = ConfigDocument::fromHub(*hub, "hub");
    ASSERT_TRUE(document) << document.error().message;

    const auto& groups = document->model().activities.at(0).controlGroups;
    ASSERT_EQ(groups.size(), 2U);
    EXPECT_EQ(groups[0].name, "HardKeys");
    ASSERT_EQ(groups[0].buttons.size(), 1U); // долгое нажатие не переносится
    EXPECT_EQ(groups[0].buttons[0].name, "VolumeUp");
    EXPECT_EQ(groups[0].buttons[0].actionId, "74521691_VolumeUp_Press");
    EXPECT_EQ(groups[1].name, "Screen");
    EXPECT_EQ(groups[1].buttons.at(0).label, "Power");

    // Кнопки переживают XML: после сохранения в XML и чтения обратно они на месте.
    const auto reopened = ConfigDocument::fromXml(document->toXml(), "again");
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->model().activities.at(0).controlGroups.size(), 2U);
}

TEST(ConfigHubDocument, MapListAloneIsAcceptedAndWithoutItNothingChanges) {
    const auto alone = harmony::formats::parseHubConfig(R"({"ButtonMaps": []})");
    ASSERT_TRUE(alone);
    EXPECT_TRUE(alone->buttonMaps.empty());

    // Без MapList.json у активности просто нет кнопок.
    auto document = hubDocument();
    EXPECT_TRUE(document.model().activities.at(0).controlGroups.empty());
}

TEST(ConfigHubDocument, EditsWorkAndUndoRestores) {
    auto document = hubDocument();
    const auto before = document.snapshot();

    ASSERT_TRUE(document.setDeviceLabel("74521691", "Другое имя"));
    EXPECT_EQ(document.model().devices[0].displayName(), "Другое имя");
    // Поля хаба не теряются при правке.
    EXPECT_FALSE(document.model().devices[0].commands[0].native.empty());

    ASSERT_TRUE(document.restore(before));
    EXPECT_EQ(document.model().devices[0].displayName(), "Smart TV");
}

TEST(ConfigHubDocument, SavesToFolderAndReopens) {
    const TempDir temp;
    auto document = hubDocument();
    ASSERT_TRUE(document.setDeviceLabel("74521691", "Телевизор"));

    const auto target = temp.path() / "out";
    ASSERT_TRUE(document.saveAs(target));
    const auto reopened = ConfigDocument::open(target);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->model().devices.at(0).displayName(), "Телевизор");
}

TEST(ConfigHubDocument, FormatSurvivesSavingToFolder) {
    const TempDir temp;
    auto document = hubDocument();
    const auto target = temp.path() / "out";
    ASSERT_TRUE(document.saveAs(target));

    const auto reopened = ConfigDocument::open(target);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->backend()->format(), ConfigFormat::Hub);
    EXPECT_FALSE(reopened->backend()->canWriteToRemote());
}

TEST(ConfigHubDocument, FormatSurvivesSavingToEzHex) {
    const TempDir temp;
    auto document = hubDocument();
    const auto file = temp.path() / "hub.EZHex";
    ASSERT_TRUE(document.saveAsEzHex(file));
    EXPECT_EQ(document.backend()->format(), ConfigFormat::Hub);

    auto reopened = ConfigDocument::open(file);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->backend()->format(), ConfigFormat::Hub);
    EXPECT_EQ(reopened->model().devices.at(0).displayName(), "Smart TV");
    const auto ezhex = reopened->toEzHex(true);
    ASSERT_FALSE(ezhex);
    EXPECT_EQ(ezhex.error().code, ErrorCode::Unsupported);
}

TEST(ConfigHubDocument, BackendIsOwnedByDocumentAndSurvivesMove) {
    auto document = hubDocument();
    const harmony::ConfigBackend* backend = document.backend();
    ASSERT_NE(backend, nullptr);
    EXPECT_EQ(document.backend(), backend);

    ConfigDocument moved = std::move(document);
    EXPECT_EQ(moved.backend(), backend);
    EXPECT_EQ(&backend->model(), &moved.model());
}

namespace {

/// Хаб без ИК-кодов: команда Bluetooth и ИК-команда стокового хаба (только имя).
constexpr std::string_view kHubWithoutCodes = R"({
  "DeviceList.json": {"DevicesWithFeatures": [
    {"Device": {"Id-": 11, "Name": "Console", "Manufacturer": "Sony", "Model": "PS5"},
     "Commands": [
       {"Name": "Home", "KeyCode": "G:HID 16 Bit:()(07000027)():1", "TransportType": 32},
       {"Name": "PowerOn", "TransportType": 1}
     ]}
  ]},
  "ActivityList.json": {"Activities": [{"Id-": -1, "Name": "PowerOff", "ActivityOrder": 0, "Roles": []}]}
})";

/// Сигнал NEC: адрес 0x04, команда @p command.
harmony::ir::IrSignal necSignal(std::uint8_t command) {
    harmony::ir::IrSignal signal;
    signal.durations = {9000, -4500};
    const std::uint32_t frame = 0x04U | (0xFBU << 8) | (static_cast<std::uint32_t>(command) << 16) |
                                (static_cast<std::uint32_t>(~command & 0xFF) << 24);
    for (int bit = 0; bit < 32; ++bit) {
        signal.durations.push_back(560);
        signal.durations.push_back(((frame >> bit) & 1U) != 0 ? -1690 : -560);
    }
    signal.durations.push_back(560);
    signal.durations.push_back(-40000);
    return signal;
}

} // namespace

TEST(ConfigHubDocument, CheckDoesNotBlameMissingTablesForCommandsWithoutCode) {
    const auto document = ConfigDocument::fromHub(*harmony::formats::parseHubConfig(kHubWithoutCodes), "hub");
    ASSERT_TRUE(document) << document.error().message;

    std::size_t missingCode = 0;
    for (const auto& problem : document->check()) {
        EXPECT_EQ(problem.what.message.find("IrProto.bin"), std::string::npos) << problem.what.message;
        EXPECT_EQ(problem.what.message.find("SsIr.bin"), std::string::npos) << problem.what.message;
        if (problem.id == "11" && problem.what.format.find("have no IR code") != std::string::npos) {
            ++missingCode;
            EXPECT_EQ(problem.severity, harmony::Problem::Severity::Warning);
            ASSERT_EQ(problem.what.args.size(), 2U);
            EXPECT_EQ(problem.what.args[0], "1"); // только ИК-команда; Bluetooth ИК-код не нужен
        }
    }
    EXPECT_EQ(missingCode, 1U);
}

TEST(ConfigHubDocument, LearningCodeTurnsCommandIntoPlainIr) {
    auto document = ConfigDocument::fromHub(*harmony::formats::parseHubConfig(kHubWithoutCodes), "hub");
    ASSERT_TRUE(document) << document.error().message;
    ASSERT_EQ(document->model().devices.at(0).commands.at(0).transport, harmony::model::Transport::Bluetooth);

    ASSERT_TRUE(document->learnCommand("11", "Home", necSignal(0x10)));

    const auto& command = *document->model().devices.at(0).findCommand("Home");
    EXPECT_EQ(command.transport, harmony::model::Transport::Ir);
    EXPECT_FALSE(command.fromDatabase);
    EXPECT_FALSE(command.code.empty());
    EXPECT_FALSE(command.native.empty()); // исходная запись хаба остаётся
}

TEST(ConfigHubDocument, RemoteWriteIsRefused) {
    auto document = hubDocument();
    EXPECT_FALSE(document.backend()->canWriteToRemote());

    const auto ezhex = document.toEzHex(true);
    ASSERT_FALSE(ezhex);
    EXPECT_EQ(ezhex.error().code, ErrorCode::Unsupported);
}

TEST(ConfigBackend, Harmony900DocumentIsEditableAndSharesModel) {
    const auto document = ConfigDocument::open(kSampleDir);
    ASSERT_TRUE(document) << document.error().message;

    const auto backend = document->backend();
    EXPECT_EQ(backend->format(), ConfigFormat::UserXml);
    EXPECT_TRUE(backend->canWriteToRemote());
    EXPECT_EQ(&backend->model(), &document->model());
    EXPECT_EQ(backend->name(), document->name());
    EXPECT_EQ(backend->location(), document->location());
    EXPECT_EQ(backend->location(), kSampleDir);
}

// B1: свойства формата — по существующему поведению, новых запретов нет.
TEST(ConfigBackend, CapabilitiesDescribeXmlFormat) {
    const auto document = ConfigDocument::open(kSampleDir);
    ASSERT_TRUE(document) << document.error().message;

    const harmony::BackendCapabilities caps = document->backend()->capabilities();
    EXPECT_TRUE(caps.writeToRemote);
    EXPECT_TRUE(caps.saveToSource);
    EXPECT_FALSE(caps.importedApproximation);
    EXPECT_TRUE(caps.powerStateKnown);
    EXPECT_TRUE(caps.commandCodesEditable);
    EXPECT_TRUE(caps.deviceTypesFromUserXml) << "словарь типов — знание формата UserXml";
    EXPECT_EQ(document->backend()->canWriteToRemote(), caps.writeToRemote);
}

TEST(ConfigBackend, CapabilitiesDescribeHubFormat) {
    const auto document = hubDocument();

    const harmony::BackendCapabilities caps = document.backend()->capabilities();
    EXPECT_FALSE(caps.writeToRemote);
    EXPECT_TRUE(caps.saveToSource); // папка хаба и .EZHex сохраняются
    EXPECT_FALSE(caps.importedApproximation);
    EXPECT_TRUE(caps.powerStateKnown);
    EXPECT_TRUE(caps.commandCodesEditable);
    EXPECT_FALSE(caps.identityKnown); // файл хаба не хранит архитектуру и skin
    EXPECT_FALSE(caps.deviceTypesFromUserXml) << "JSON хаба не хранит словаря типов";
}

TEST(ConfigBackend, CapabilitiesDescribeBinaryImport) {
    auto document = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 72), "650");
    ASSERT_TRUE(document) << document.error().message;

    const harmony::BackendCapabilities caps = document->backend()->capabilities();
    EXPECT_FALSE(caps.writeToRemote);
    EXPECT_FALSE(caps.saveToSource); // исходный HID-образ только сохраняется рядом
    EXPECT_TRUE(caps.importedApproximation);
    EXPECT_FALSE(caps.powerStateKnown);
    EXPECT_TRUE(caps.commandCodesEditable);
    EXPECT_FALSE(caps.deviceTypesFromUserXml) << "импорт: словарь типов — только знание UserXml";
}

TEST(ConfigBackend, BinaryImportCapabilitiesSurviveSavedProject) {
    auto document = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 72), "650");
    ASSERT_TRUE(document) << document.error().message;
    const auto saved = document->toEzHex(false);
    ASSERT_TRUE(saved) << saved.error().message;

    const auto reopened = ConfigDocument::fromEzHex(*saved, "project");
    ASSERT_TRUE(reopened) << reopened.error().message;
    const harmony::BackendCapabilities caps = reopened->backend()->capabilities();
    EXPECT_FALSE(caps.writeToRemote);
    EXPECT_FALSE(caps.saveToSource);
    EXPECT_TRUE(caps.importedApproximation);
    EXPECT_FALSE(caps.powerStateKnown);
}

TEST(ConfigBackend, NewDocumentHasNoLocation) {
    const auto document = ConfigDocument::createNew("Тест");

    const auto backend = document.backend();
    EXPECT_EQ(backend->format(), ConfigFormat::UserXml);
    EXPECT_TRUE(backend->canWriteToRemote());
    EXPECT_TRUE(backend->location().empty());
}

TEST(ConfigBackend, Harmony900EditStillWorks) {
    auto document = ConfigDocument::open(kSampleDir);
    ASSERT_TRUE(document) << document.error().message;
    ASSERT_FALSE(document->model().devices.empty());
    const std::string id = document->model().devices[0].id;

    ASSERT_TRUE(document->setDeviceLabel(id, "Переименовано"));
    EXPECT_EQ(document->model().devices[0].displayName(), "Переименовано");
}

// I5: файл хаба не несёт аппаратного id (ни skin, ни модели), поэтому программа называет его
// строкой каталога, а не 900 по умолчанию. Identity у формата нет — это поле возможностей.
TEST(ConfigHubDocument, HubTakesItsModelFromTheCatalog) {
    const auto document = hubDocument();
    EXPECT_EQ(document.targetRemote(), "home-hub");
    EXPECT_EQ(document.backend()->format(), ConfigFormat::Hub);
    EXPECT_FALSE(document.backend()->canWriteToRemote());
    EXPECT_FALSE(document.backend()->capabilities().identityKnown);
}

// Имя хаба и признак формата — свойства самого XML: переживают сохранение и открытие.
TEST(ConfigHubDocument, HubModelSurvivesSavingAndReopening) {
    const auto document = hubDocument();
    const auto reopened = ConfigDocument::fromXml(document.toXml(), "again");
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->targetRemote(), "home-hub");
    EXPECT_EQ(reopened->backend()->format(), ConfigFormat::Hub);
}

// Кнопки хаба назначаются без профиля (A): список клавиш берётся из самой конфигурации,
// а не из оформления пульта.
TEST(ConfigHubDocument, HubKeysAreAssignedWithoutProfile) {
    auto document = ConfigDocument::fromHub(*harmony::formats::parseHubConfig(kMapListJson), "hub");
    ASSERT_TRUE(document) << document.error().message;
    const auto keys = harmony::modelKeys(document->targetModel(), {}, {}, &document->model());
    EXPECT_FALSE(keys.complete) << "профиля нет — список не исчерпывающий";
    EXPECT_TRUE(std::ranges::any_of(keys.keys, [](const harmony::ModelKey& key) {
        return key.name == "VolumeUp" && key.source == harmony::KeySource::Config;
    })) << "аппаратная клавиша конфигурации не попала в список модели";
}

// У хаба нет identity: проверка не называет skin 61 (900 по умолчанию) противоречием модели.
TEST(ConfigHubDocument, HubCheckDoesNotWarnAboutTheDefaultSkin) {
    const auto document = hubDocument();
    const auto problems = document.check();
    EXPECT_TRUE(std::ranges::none_of(problems, [](const harmony::Problem& problem) {
        return problem.what.format.find("belongs to model") != std::string::npos;
    }));
}

// Словарь имён типов активностей — знание формата UserXml (U7). ActivityList.json имени типа
// не присылает, и словаря хаба программа не знает: утверждать, что такого типа нет, не может.
TEST(ConfigHubDocument, HubActivityTypeIsNotClaimedUnknown) {
    auto document = hubDocument();
    // Id и имя копируются: любая правка пересобирает модель из XML (`detail::commit`), поэтому
    // ссылка на активность после `updateActivity()` не действительна.
    const std::string id = document.model().activities.front().id;
    const std::string type = document.model().activities.front().type;
    EXPECT_TRUE(type.empty()) << "ActivityList.json не присылает имени типа";

    const harmony::ActivityDraft draft = harmony::draftOf(document.model().activities.front());
    const auto result = document.updateActivity(id, draft, false);
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_TRUE(document.model().findActivity(id)->type.empty());
}
