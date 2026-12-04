/**
 * @file configAddTest.cpp
 * @brief Тесты добавления: перенос устройства с ИК-данными, новая активность, ActionLists.xml.
 */

#include "configFixtures.h"
#include "formatFixtures.h"

#include "harmony/core/configDocument.h"
#include "harmony/core/formats/irTables.h"
#include "harmony/core/undo/documentEdit.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>

using harmony::ActivityDraft;
using harmony::ConfigDocument;
using harmony::ErrorCode;
namespace formats = harmony::formats;

namespace {

// Конфигурация реального пульта — встроенный пример приложения (данные, перенесённые
// из tests/data/userconfig). Тесты читают её напрямую: содержимое совпадает с ожиданиями.
const std::filesystem::path kSampleDir = std::filesystem::path(HARMONY_SOURCE_DIR) / "app" / "resources" / "demo";

constexpr const char* kTv = "92555930";       ///< Hisense: протокол 1, входы HDMI1…
constexpr const char* kReceiver = "82969357"; ///< Denon: протоколы 2 и 3
constexpr const char* kPs4 = "90581251";      ///< Без команд и без состояния питания

std::string readText(const std::filesystem::path& file) {
    std::ifstream stream(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

formats::Bytes readBytes(const std::filesystem::path& file) {
    const std::string text = readText(file);
    return {text.begin(), text.end()};
}

/// Временная папка теста, удаляется в конце.
class TempDir {
public:
    TempDir() : path_(std::filesystem::temp_directory_path() /
                      ("harmony-add-" + std::to_string(reinterpret_cast<std::uintptr_t>(this)))) {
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

ConfigDocument openSample() {
    auto document = ConfigDocument::open(kSampleDir);
    EXPECT_TRUE(document) << document.error().message;
    return std::move(*document);
}

std::size_t count(const std::string& text, const std::string& what) {
    std::size_t n = 0;
    for (auto at = text.find(what); at != std::string::npos; at = text.find(what, at + 1)) {
        ++n;
    }
    return n;
}

} // namespace

// --- Перенос устройства -------------------------------------------------------

TEST(ImportDevice, CarriesIrProtocolsIntoNewConfig) {
    TempDir temp;
    const ConfigDocument source = openSample();
    ConfigDocument target = ConfigDocument::createNew("Новая");

    auto id = target.importDevice(source, kReceiver);
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_EQ(*id, kReceiver); // id свободен — сохраняется
    ASSERT_TRUE(target.saveAs(temp.path()));

    // Каждая команда указывает на тот же протокол, что и в источнике, — под новым номером.
    auto sourceTable = formats::parseIrProto(readBytes(kSampleDir / "IrProto.bin"));
    auto targetTable = formats::parseIrProto(readBytes(temp.path() / "IrProto.bin"));
    ASSERT_TRUE(sourceTable && targetTable);
    EXPECT_EQ(targetTable->entries.size(), 2U); // у ресивера два протокола из пяти
    const auto* before = source.model().findDevice(kReceiver);
    const auto* after = target.model().findDevice(kReceiver);
    ASSERT_NE(after, nullptr);
    ASSERT_EQ(after->commands.size(), before->commands.size());
    for (std::size_t i = 0; i < after->commands.size(); ++i) {
        const auto& old = before->commands[i];
        const auto& moved = after->commands[i];
        EXPECT_EQ(targetTable->entries[static_cast<std::size_t>(moved.protocol)],
                  sourceTable->entries[static_cast<std::size_t>(old.protocol)]) << moved.name;
        EXPECT_EQ(moved.code.substr(6), old.code.substr(6)) << moved.name; // меняется только номер
    }

    // Хеш протоколов — один и тот же в обоих XML и в обёртке IrProto.bin.
    const std::string hash = formats::protocolHash(readBytes(temp.path() / "IrProto.bin"));
    EXPECT_EQ(target.model().protocolsHash.value_or(""), hash);
    EXPECT_NE(readText(temp.path() / "UserConfiguration.xml").find("<Hash>" + hash + "</Hash>"),
              std::string::npos);
    const std::string actions = readText(temp.path() / "ActionLists.xml");
    EXPECT_NE(actions.find("<Hash>" + hash + "</Hash>"), std::string::npos);
    // Действия кнопок устройства попали в ActionLists.xml.
    EXPECT_EQ(count(actions, "<ActionList "), 215U);
}

TEST(ImportDevice, NewDeviceIsSwitchedOffEverywhere) {
    const ConfigDocument source = openSample();
    ConfigDocument target = ConfigDocument::createNew("Новая");

    ASSERT_TRUE(target.importDevice(source, kTv));
    ASSERT_TRUE(target.importDevice(source, kPs4));

    const auto& powerOff = target.model().activities.front();
    EXPECT_NE(std::ranges::find(powerOff.powerOff, kTv), powerOff.powerOff.end());
    const std::string xml = target.toXml();
    // «Выключить всё» шлёт выключение только тому, чьё питание пульт отслеживает.
    EXPECT_NE(xml.find("<Parameter name=\"DeviceId\">92555930</Parameter><Parameter name=\"State\">Power"),
              std::string::npos);
    EXPECT_EQ(xml.find("<Parameter name=\"DeviceId\">90581251</Parameter><Parameter name=\"State\">Power"),
              std::string::npos);
}

TEST(ImportDevice, DuplicateGetsNewIdAndNameAndSharesProtocols) {
    TempDir temp;
    const ConfigDocument source = openSample();
    ConfigDocument target = openSample();

    auto id = target.importDevice(source, kTv);
    ASSERT_TRUE(id) << id.error().message;

    EXPECT_NE(*id, kTv);
    const auto* copy = target.model().findDevice(*id);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(copy->label, "Hisense 65U7HQ (2)");
    // Ссылки внутри устройства переименованы: кнопки шлют команды копии.
    for (const auto& group : copy->controlGroups) {
        for (const auto& button : group.buttons) {
            EXPECT_TRUE(button.actionId.starts_with(*id + "_")) << button.actionId;
        }
    }
    // Протокол уже был — таблица не растёт, хеш прежний.
    ASSERT_TRUE(target.saveAs(temp.path()));
    EXPECT_EQ(readBytes(temp.path() / "IrProto.bin"), readBytes(kSampleDir / "IrProto.bin"));
    EXPECT_EQ(target.model().protocolsHash.value_or(""), "0x8595F4FF");
}

namespace {

/// Источник переноса, собранный в коде: пять протоколов (XML ссылается на №4) и два сырых
/// кода (XML ссылается на №1). Ожидания теста следуют из этой конструкции, а не из чужого файла.
ConfigDocument::Files sourceTables(const std::string& xml) {
    ConfigDocument::Files files;
    files.userConfiguration = xml;
    formats::IrTable protocols;
    for (const std::uint8_t marker : {0x11, 0x22, 0x33, 0x44, 0x55})
        protocols.entries.push_back(harmony::test::protocolEntry(marker));
    files.irProto = formats::writeIrProto(protocols);
    formats::IrTable raw;
    raw.entries.push_back({0x01, 0x4B, 0x00});
    raw.entries.push_back({0x01, 0x4B, 0x01});
    files.ssIr = formats::writeSsIr(raw);
    return files;
}

/// XML источника: сырой код №1 и команда протокола №4.
constexpr const char* kSourceXml =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Root><Device><Id>11111111</Id><Type>Amplifier</Type>"
    "<Presentation><Label>Усилитель</Label></Presentation><Commands>"
    "<Command><Name>PowerOn</Name><Data><Protocol>-1</Protocol><Code>0xFFFF0100</Code></Data></Command>"
    "<Command><Name>Mute</Name><Data><Protocol>4</Protocol><Code>0x0400F40101</Code></Data></Command>"
    "</Commands></Device></Root>";

} // namespace

TEST(ImportDevice, CarriesRawCodes) {
    // Источник: устройство с сырым кодом №1 и командой с протоколом 4 (таблицы — из кода).
    const ConfigDocument::Files sourceFiles = sourceTables(kSourceXml);
    auto source = ConfigDocument::fromFiles(sourceFiles, "источник");
    ASSERT_TRUE(source) << source.error().message;
    ConfigDocument target = ConfigDocument::createNew("Новая");
    TempDir temp;

    auto imported = target.importDevice(*source, "11111111");
    ASSERT_TRUE(imported) << imported.error().message;
    ASSERT_TRUE(target.saveAs(temp.path() / "цель"));

    const auto* device = target.model().findDevice("11111111");
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(device->commands[0].code, "0xFFFF0000"); // сырой код №1 стал №0
    EXPECT_EQ(device->commands[1].protocol, 0);
    EXPECT_EQ(device->commands[1].code, "0x0000F40101"); // протокол №4 стал №0
    auto raw = formats::parseSsIr(readBytes(temp.path() / "цель" / "SsIr.bin"));
    auto rawSource = formats::parseSsIr(sourceFiles.ssIr);
    ASSERT_TRUE(raw && rawSource);
    ASSERT_EQ(raw->entries.size(), 1U);
    EXPECT_EQ(raw->entries[0], rawSource->entries[1]);
}

TEST(ImportDevice, FailsCleanlyWithoutSourceTables) {
    // Документ без IrProto.bin (только XML): перенос его устройств невозможен — и ничего не меняется.
    std::ifstream file(kSampleDir / "UserConfiguration.xml", std::ios::binary);
    const std::string xml{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    auto source = ConfigDocument::fromXml(xml, "без таблиц");
    ASSERT_TRUE(source);
    ConfigDocument target = ConfigDocument::createNew("Новая");
    const std::string before = target.toXml();

    const auto id = target.importDevice(*source, kTv);

    ASSERT_FALSE(id);
    EXPECT_EQ(id.error().code, ErrorCode::Format);
    EXPECT_EQ(target.toXml(), before);
    EXPECT_EQ(target.importDevice(*source, "нет").error().code, ErrorCode::NotFound);
}

TEST(ImportDevice, RenamesReferencesInsideTheCopy) {
    const ConfigDocument source = openSample();
    ConfigDocument target = openSample();

    auto id = target.importDevice(source, kTv);
    ASSERT_TRUE(id) << id.error().message;
    const auto* copy = target.model().findDevice(*id);
    ASSERT_NE(copy, nullptr);

    // Решение: ссылки внутри копии — DeviceId шагов состояний — указывают на новый id.
    bool hasStep = false;
    for (const auto& state : copy->states) {
        for (const auto& group : state.groups) {
            for (const auto& action : group.actions) {
                for (const auto& step : action.steps) {
                    hasStep = true;
                    for (const auto& [name, value] : step.parameters) {
                        if (name == "DeviceId") {
                            EXPECT_EQ(value, *id) << step.operation;
                        }
                    }
                }
            }
        }
    }
    EXPECT_TRUE(hasStep) << "в образце у телевизора есть шаги состояний";
}

TEST(ImportDevice, UndoRemovesDeviceAndProtocols) {
    TempDir temp;
    const ConfigDocument source = openSample();
    ConfigDocument target = ConfigDocument::createNew("Новая");
    harmony::undo::UndoStack stack;

    auto command = harmony::undo::editDocument(target, "Добавить", [&](ConfigDocument& d) {
        auto id = d.importDevice(source, kReceiver);
        return id ? harmony::Result<void>{} : std::unexpected(id.error());
    });
    ASSERT_TRUE(command);
    stack.push(std::move(*command));
    stack.undo();

    EXPECT_TRUE(target.model().devices.empty());
    ASSERT_TRUE(target.saveAs(temp.path()));
    EXPECT_TRUE(formats::parseIrProto(readBytes(temp.path() / "IrProto.bin"))->entries.empty());
}

// --- Новая активность ---------------------------------------------------------

TEST(AddActivity, AssignsButtonsByRoles) {
    ConfigDocument document = openSample();
    ActivityDraft draft;
    draft.label = "Кино";
    draft.type = "VirtualDvd";
    draft.devices = {kTv, kReceiver};
    draft.controlDevice = kTv;
    draft.volumeDevice = kReceiver;
    draft.displayDevice = kTv;
    draft.inputs = {{kTv, "HDMI2"}};

    auto id = document.addActivity(draft);
    ASSERT_TRUE(id) << id.error().message;

    const auto* activity = document.model().findActivity(*id);
    ASSERT_NE(activity, nullptr);
    EXPECT_EQ(document.model().activities.back().id, *id); // в конце списка
    EXPECT_EQ(activity->label, "Кино");
    EXPECT_EQ(activity->powerOn, (std::vector<std::string>{kTv, kReceiver}));
    EXPECT_EQ(activity->powerOff.size(), document.model().devices.size() - 2);

    std::map<std::string, std::string> keys;
    for (const auto& group : activity->controlGroups) {
        for (const auto& button : group.buttons) {
            keys[button.name] = button.actionId;
        }
    }
    EXPECT_EQ(keys["VolumeUp"], std::string(kReceiver) + "_VolumeUp_Hold");
    EXPECT_EQ(keys["Menu"], std::string(kTv) + "_Menu_Hold");
    EXPECT_EQ(keys["Number5"], std::string(kTv) + "_5_Hold");
    EXPECT_NE(document.toXml().find("<Parameter name=\"State\">Input</Parameter><Parameter "
                                    "name=\"Value\">HDMI2</Parameter>"),
              std::string::npos);
}

TEST(AddActivity, VolumeRoleFallsBackToControlDevice) {
    ConfigDocument document = openSample();
    ActivityDraft draft;
    draft.label = "Музыка";
    draft.type = "VirtualCdMulti";
    draft.devices = {kTv, kReceiver};
    draft.controlDevice = kReceiver;
    draft.displayDevice = kTv;

    auto id = document.addActivity(draft);
    ASSERT_TRUE(id) << id.error().message;
    const auto* activity = document.model().findActivity(*id);
    ASSERT_NE(activity, nullptr);

    // Решения: порядок ролей — DEFAULT, DISPLAY, VOLUME; громкость — устройство управления,
    // если своё не указано; роль всегда с <Presentation/> (факт элемента).
    ASSERT_EQ(activity->roles.size(), 3U);
    EXPECT_EQ(activity->roles[0].name, "DEFAULT");
    EXPECT_EQ(activity->roles[1].name, "DISPLAY");
    EXPECT_EQ(activity->roles[1].deviceId, kTv);
    EXPECT_EQ(activity->roles[2].name, "VOLUME");
    EXPECT_EQ(activity->roles[2].deviceId, kReceiver);
    for (const auto& role : activity->roles) {
        EXPECT_TRUE(role.presentation) << role.name;
    }
}

TEST(AddActivity, SavedActivityGetsActionLists) {
    TempDir temp;
    ConfigDocument document = openSample();
    ActivityDraft draft;
    draft.label = "Только ресивер";
    draft.type = "VirtualCdMulti";
    draft.devices = {kReceiver};

    ASSERT_TRUE(document.addActivity(draft));
    ASSERT_TRUE(document.saveAs(temp.path()));

    // Кнопки ресивера уже были в образце — новых действий нет; файл прежний.
    EXPECT_EQ(readText(temp.path() / "ActionLists.xml"), readText(kSampleDir / "ActionLists.xml"));
    auto reopened = ConfigDocument::open(temp.path());
    ASSERT_TRUE(reopened);
    EXPECT_EQ(reopened->model().activities.back().label, "Только ресивер");
}

TEST(AddActivity, AcceptsEveryHarmonyType) {
    // Все 23 типа Harmony 900: активность создаётся, тип и свойства — по типу.
    EXPECT_EQ(harmony::activityTypes().size(), 23U);
    for (const std::string& type : harmony::activityTypes()) {
        ConfigDocument document = openSample();
        ActivityDraft draft;
        draft.label = type;
        draft.type = type;
        draft.devices = {kTv};
        auto id = document.addActivity(draft);
        ASSERT_TRUE(id) << type << ": " << id.error().message;
        EXPECT_EQ(document.model().findActivity(*id)->type, type);
        EXPECT_NE(document.toXml().find("<Property name=\"ControlGroup_Hard Buttons\">True</Property>"),
                  std::string::npos);
    }
    // Радио — с каналами, но без телепрограммы.
    ConfigDocument document = openSample();
    ActivityDraft draft;
    draft.label = "Радио";
    draft.type = "VirtualRadioSimple";
    draft.devices = {kReceiver};
    ASSERT_TRUE(document.addActivity(draft));
    const std::string xml = document.toXml();
    const std::string added = xml.substr(xml.rfind("<Activity>"));
    EXPECT_NE(added.find("ChannelButtonBehaviour"), std::string::npos);
    EXPECT_EQ(added.find("GuideButtonMode"), std::string::npos);
}

TEST(AddActivity, RejectsBadDrafts) {
    ConfigDocument document = openSample();
    const std::string before = document.toXml();
    ActivityDraft draft;
    draft.label = "X";

    EXPECT_EQ(document.addActivity(draft).error().code, ErrorCode::Format); // нет устройств
    draft.devices = {"нет"};
    EXPECT_EQ(document.addActivity(draft).error().code, ErrorCode::NotFound);
    draft.devices = {kTv};
    draft.volumeDevice = kReceiver; // не включается в активности
    EXPECT_EQ(document.addActivity(draft).error().code, ErrorCode::Format);
    draft.volumeDevice.clear();
    draft.inputs = {{kTv, "SCART"}}; // такого входа нет
    EXPECT_EQ(document.addActivity(draft).error().code, ErrorCode::Format);
    draft.inputs.clear();
    draft.label.clear();
    EXPECT_EQ(document.addActivity(draft).error().code, ErrorCode::Format);
    EXPECT_EQ(document.toXml(), before);
}

// Словарь имён типов активностей — знание формата UserXml (U7): он собран по настоящим
// конфигурациям этого формата. Документ другого формата по нему не проверяется: словаря
// бинарного импорта нет, и утверждать, что имени нет, программа не может.
TEST(AddActivity, TypeDictionaryAppliesOnlyToTheUserXmlFormat) {
    auto xml = openSample();
    ActivityDraft draft;
    draft.label = "X";
    draft.type = "Generic";            // имени нет в словаре UserXml
    draft.devices = {kTv};
    EXPECT_EQ(xml.addActivity(draft).error().code, ErrorCode::Format);

    auto document = ConfigDocument::fromEzHex(harmony::test::minimalEzHex(14, 75), "imported");
    ASSERT_TRUE(document) << document.error().message;
    ASSERT_EQ(document->backend()->format(), harmony::ConfigFormat::BinaryHid);
    ASSERT_FALSE(document->model().devices.empty());

    ActivityDraft imported;
    imported.label = "Импорт";
    imported.type = "Generic";         // имя, которое дал наш импорт (binaryHid.cpp)
    imported.devices = {document->model().devices.front().id};
    auto id = document->addActivity(imported);
    ASSERT_TRUE(id) << id.error().message;
    EXPECT_EQ(document->model().findActivity(*id)->type, "Generic");
}

TEST(AddActivity, WorksInNewConfigAfterImport) {
    TempDir temp;
    const ConfigDocument source = openSample();
    ConfigDocument document = ConfigDocument::createNew("С нуля");
    ASSERT_TRUE(document.importDevice(source, kTv));
    ActivityDraft draft;
    draft.label = "Смотреть ТВ";
    draft.devices = {kTv};

    auto id = document.addActivity(draft);
    ASSERT_TRUE(id) << id.error().message;
    ASSERT_TRUE(document.saveAs(temp.path()));

    auto reopened = ConfigDocument::open(temp.path());
    ASSERT_TRUE(reopened) << reopened.error().message;
    ASSERT_EQ(reopened->model().activities.size(), 2U);
    const auto& activity = reopened->model().activities.back();
    EXPECT_EQ(activity.type, "VirtualTelevisionN");
    EXPECT_FALSE(activity.controlGroups.empty());
    // Каждая кнопка активности описана в ActionLists.xml.
    const std::string actions = readText(temp.path() / "ActionLists.xml");
    for (const auto& group : activity.controlGroups) {
        for (const auto& button : group.buttons) {
            EXPECT_NE(actions.find("name=\"" + button.actionId + "\""), std::string::npos) << button.actionId;
        }
    }
}

TEST(AddActivity, PlanSkipsMissingCommands) {
    const ConfigDocument document = openSample();
    ActivityDraft draft;
    draft.devices = {kPs4};
    draft.controlDevice = kPs4;

    EXPECT_TRUE(harmony::planHardButtons(document.model(), draft).empty()); // у PS4 нет команд
}

TEST(ImportDevice, CheckIrDataExplainsMissingTables) {
    EXPECT_TRUE(openSample().checkIrData());
    std::ifstream file(kSampleDir / "UserConfiguration.xml", std::ios::binary);
    const std::string xml{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    auto bare = ConfigDocument::fromXml(xml, "только XML");
    ASSERT_TRUE(bare);
    const auto checked = bare->checkIrData();
    ASSERT_FALSE(checked);
    EXPECT_NE(checked.error().message.find("IrProto.bin"), std::string::npos);
}

TEST(ImportDevice, FailedBatchLeavesDocumentUntouched) {
    // Перенос нескольких устройств одним шагом: второе не переносится — первое тоже откатывается.
    const ConfigDocument source = openSample();
    ConfigDocument target = ConfigDocument::createNew("Новая");
    const std::string before = target.toXml();

    auto command = harmony::undo::editDocument(target, "Добавить", [&](ConfigDocument& d) -> harmony::Result<void> {
        if (auto first = d.importDevice(source, kTv); !first) {
            return std::unexpected(first.error());
        }
        auto second = d.importDevice(source, "нет такого");
        return second ? harmony::Result<void>{} : std::unexpected(second.error());
    });

    EXPECT_FALSE(command);
    EXPECT_EQ(target.toXml(), before);
}

// --- Новое устройство и выученные команды -------------------------------------

namespace {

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

TEST(LearnedCommands, CreatesEmptyDeviceSwitchedOffEverywhere) {
    ConfigDocument document = openSample();
    harmony::DeviceDraft draft{.label = "Проектор", .type = "Projector", .manufacturer = "Epson", .model = "EH-TW"};

    auto id = document.createDevice(draft);
    ASSERT_TRUE(id) << id.error().message;

    const auto* device = document.model().findDevice(*id);
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(device->label, "Проектор");
    EXPECT_EQ(device->type, "Projector");
    EXPECT_TRUE(device->commands.empty());
    EXPECT_FALSE(device->powerControlled);
    for (const auto& activity : document.model().activities) {
        EXPECT_NE(std::ranges::find(activity.powerOff, *id), activity.powerOff.end()) << activity.label;
    }
    EXPECT_EQ(document.createDevice({}).error().code, ErrorCode::Format);
}

TEST(LearnedCommands, LearnsAndReplacesRawCommands) {
    TempDir temp;
    ConfigDocument document = ConfigDocument::createNew("С нуля");
    auto id = document.createDevice({.label = "ТВ", .type = "Television", .manufacturer = "", .model = ""});
    ASSERT_TRUE(id);

    ASSERT_TRUE(document.learnCommand(*id, "VolumeUp", necSignal(0x02)));
    ASSERT_TRUE(document.learnCommand(*id, "Mute", necSignal(0x09)));
    ASSERT_TRUE(document.learnCommand(*id, "VolumeUp", necSignal(0x03))); // выучили заново

    const auto* device = document.model().findDevice(*id);
    ASSERT_EQ(device->commands.size(), 2U);
    EXPECT_EQ(device->commands[0].protocol, -1);
    auto signal = document.commandSignal(*id, "VolumeUp");
    ASSERT_TRUE(signal);
    EXPECT_EQ(harmony::ir::decode(*signal)->command, 0x03U);

    // После сохранения и открытия — те же сигналы.
    ASSERT_TRUE(document.saveAs(temp.path()));
    auto reopened = ConfigDocument::open(temp.path());
    ASSERT_TRUE(reopened);
    EXPECT_EQ(harmony::ir::decode(*reopened->commandSignal(*id, "Mute"))->command, 0x09U);
    EXPECT_TRUE(reopened->checkIrData());
}

TEST(LearnedCommands, PowerCommandsDescribePower) {
    ConfigDocument document = ConfigDocument::createNew("С нуля");
    auto toggle = document.createDevice({.label = "Плеер", .type = "DvdCd", .manufacturer = "", .model = ""});
    auto discrete = document.createDevice({.label = "ТВ", .type = "Television", .manufacturer = "", .model = ""});
    ASSERT_TRUE(toggle && discrete);

    ASSERT_TRUE(document.learnCommand(*toggle, "PowerToggle", necSignal(0x10)));
    ASSERT_TRUE(document.learnCommand(*discrete, "PowerOn", necSignal(0x11)));
    EXPECT_FALSE(document.model().findDevice(*discrete)->powerControlled); // одного «вкл» мало
    ASSERT_TRUE(document.learnCommand(*discrete, "PowerOff", necSignal(0x12)));

    EXPECT_TRUE(document.model().findDevice(*toggle)->powerControlled);
    EXPECT_TRUE(document.model().findDevice(*discrete)->powerControlled);
    const std::string xml = document.toXml();
    EXPECT_NE(xml.find("<NextAction><Action><Target>Device</Target><Operation><Name>SendCommand</Name>"
                       "<Parameter name=\"DeviceId\">" + *toggle + "</Parameter><Parameter name=\"Command\">PowerToggle"),
              std::string::npos);
    EXPECT_NE(xml.find("<Name>Off</Name></SetAction>"), std::string::npos);
    // «Выключить всё» теперь выключает оба.
    EXPECT_NE(xml.find("<Parameter name=\"DeviceId\">" + *discrete + "</Parameter><Parameter name=\"State\">Power</Parameter>"),
              std::string::npos);
    // Новую активность с этим устройством пульт сможет включить.
    harmony::ActivityDraft activity;
    activity.label = "Кино";
    activity.devices = {*discrete};
    EXPECT_TRUE(document.addActivity(activity));
}

TEST(LearnedCommands, ClearsButtonsAndStartStepsBeforeRemoving) {
    ConfigDocument document = openSample();
    ASSERT_FALSE(document.commandUsage(kTv, "Home").empty()); // кнопки и запуск «ТВ + AV»

    ASSERT_TRUE(document.clearCommandUses(kTv, "Home"));
    EXPECT_TRUE(document.commandUsage(kTv, "Home").empty());
    EXPECT_TRUE(document.removeCommand(kTv, "Home"));

    // Описание питания так не чистится — его правят в своём окне.
    ASSERT_TRUE(document.clearCommandUses(kTv, "PowerToggle"));
    EXPECT_FALSE(document.commandUsage(kTv, "PowerToggle").empty());
    EXPECT_EQ(document.clearCommandUses(kTv, "НетТакой").error().code, ErrorCode::NotFound);
}

TEST(LearnedCommands, RemovesOnlyUnusedCommands) {
    ConfigDocument document = openSample();

    const auto usage = document.commandUsage(kTv, "Menu");
    EXPECT_FALSE(usage.empty());
    EXPECT_EQ(document.removeCommand(kTv, "Menu").error().code, ErrorCode::Unsupported);
    EXPECT_FALSE(document.commandUsage(kTv, "PowerToggle").empty()); // описание питания

    // У телевизора в образце каждая команда где-то задействована — удаляем новую.
    ASSERT_TRUE(document.learnCommand(kTv, "Netflix", necSignal(0x20)));
    ASSERT_TRUE(document.commandUsage(kTv, "Netflix").empty());
    ASSERT_TRUE(document.removeCommand(kTv, "Netflix"));
    EXPECT_EQ(document.model().findDevice(kTv)->findCommand("Netflix"), nullptr);
    EXPECT_EQ(document.removeCommand(kTv, "Netflix").error().code, ErrorCode::NotFound);
    // Команда по протоколу: сигнал собирается из IrProto.bin.
    const auto menu = document.commandDetails(kTv, "Menu");
    ASSERT_TRUE(menu) << menu.error().message;
    EXPECT_FALSE(menu->learned);
    EXPECT_FALSE(menu->signal.durations.empty());
}

TEST(LearnedCommands, ExistingPowerDescriptionIsNotTouched) {
    ConfigDocument document = ConfigDocument::createNew("С нуля");
    auto id = document.createDevice({.label = "ТВ", .type = "Television", .manufacturer = "", .model = ""});
    ASSERT_TRUE(id);
    ASSERT_TRUE(document.learnCommand(*id, "PowerOn", necSignal(0x11)));
    ASSERT_TRUE(document.learnCommand(*id, "PowerOff", necSignal(0x12)));

    // Решение: описание питания настраивается один раз — выучивание PowerToggle его не заменяет.
    const auto* device = document.model().findDevice(*id);
    ASSERT_NE(device, nullptr);
    ASSERT_EQ(device->states.size(), 1U);
    EXPECT_EQ(device->states.front().id, "Power");
    ASSERT_EQ(device->states.front().groups.size(), 1U);
    EXPECT_EQ(device->states.front().groups.front().name, "DiscreteActions");
    ASSERT_TRUE(document.learnCommand(*id, "PowerToggle", necSignal(0x10)));
    // Модель после правки — новая: устройство нужно смотреть заново.
    device = document.model().findDevice(*id);
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(device->states.size(), 1U);
    // Группы не меняются: была одна DiscreteActions — осталась одна.
    ASSERT_EQ(device->states.front().groups.size(), 1U);
    EXPECT_EQ(device->states.front().groups.front().name, "DiscreteActions") << "описание не перестроено";
}

TEST(LearnedCommands, PowerDelayDependsOnDeviceType) {
    ConfigDocument document = ConfigDocument::createNew("С нуля");
    auto projector = document.createDevice({.label = "Проектор", .type = "Projector", .manufacturer = "", .model = ""});
    auto player = document.createDevice({.label = "Плеер", .type = "DvdCd", .manufacturer = "", .model = ""});
    ASSERT_TRUE(projector && player);
    ASSERT_TRUE(document.learnCommand(*projector, "PowerToggle", necSignal(0x10)));
    ASSERT_TRUE(document.learnCommand(*player, "PowerToggle", necSignal(0x11)));

    // Решение: телевизорам и проекторам нужна пауза подольше, прежде чем слать остальное.
    const auto* tv = document.model().findDevice(*projector);
    const auto* dvd = document.model().findDevice(*player);
    ASSERT_NE(tv, nullptr);
    ASSERT_NE(dvd, nullptr);
    ASSERT_TRUE(tv->states.front().delayMs);
    EXPECT_EQ(*tv->states.front().delayMs, 8000);
    ASSERT_TRUE(dvd->states.front().delayMs);
    EXPECT_EQ(*dvd->states.front().delayMs, 3000);
}

// Решения о канале и пометке «из базы» проверяет ConfigHubDocument.LearningCodeTurnsCommandIntoPlainIr
// (там команда из базы с Bluetooth-каналом) — не повторяем их здесь.

// --- Предел SsIr.bin: номер сырого кода — один байт (до 255) -----------------------

namespace {

/// Новый документ с устройством, у которого в SsIr.bin уже 256 записей (номера 0…255).
struct FullRawTable {
    ConfigDocument document;
    std::string deviceId;
};

FullRawTable fullRawTable() {
    FullRawTable full{ConfigDocument::createNew("Полная"), {}};
    auto id = full.document.createDevice({.label = "ТВ", .type = "Television", .manufacturer = "", .model = ""});
    EXPECT_TRUE(id);
    full.deviceId = id ? *id : std::string();
    for (int i = 0; i <= 0xFF; ++i) {
        EXPECT_TRUE(full.document.learnCommand(full.deviceId, "C" + std::to_string(i),
                                               necSignal(static_cast<std::uint8_t>(i))))
            << i;
    }
    return full;
}

} // namespace

TEST(LearnedCommands, RefusesCodeNumberAbove255) {
    FullRawTable full = fullRawTable();
    const std::string before = full.document.toXml();
    harmony::ir::IrSignal other = necSignal(0x01);
    other.frequency = 40000; // другой сигнал — нужна новая запись

    const auto learned = full.document.learnCommand(full.deviceId, "Extra", other);

    ASSERT_FALSE(learned);
    EXPECT_EQ(learned.error().code, ErrorCode::Format);
    EXPECT_EQ(full.document.toXml(), before);
    // Сигнал, который уже есть в таблице, места не требует.
    EXPECT_TRUE(full.document.learnCommand(full.deviceId, "Again", necSignal(0x05)));
}

TEST(ImportDevice, RefusesRawCodeNumberAbove255) {
    // Источник — из кода: сырой код №1. Цель уже содержит коды 0…255, поэтому перенос
    // потребовал бы код №256 — номер сырого кода один байт.
    auto source = ConfigDocument::fromFiles(
        sourceTables("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Root><Device><Id>11111111</Id>"
                     "<Type>Amplifier</Type><Presentation><Label>Усилитель</Label></Presentation><Commands>"
                     "<Command><Name>PowerOn</Name><Data><Protocol>-1</Protocol><Code>0xFFFF0100</Code></Data></Command>"
                     "</Commands></Device></Root>"),
        "источник");
    ASSERT_TRUE(source) << source.error().message;
    FullRawTable full = fullRawTable();
    const std::string before = full.document.toXml();

    const auto imported = full.document.importDevice(*source, "11111111");

    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, ErrorCode::Format);
    EXPECT_EQ(full.document.toXml(), before);
}

/// Протоколом не вышло (IrProto.bin не читается) — команда сохраняется сигналом в SsIr.bin.
TEST(ProtocolCommands, FallBackToSignalWhenIrProtoIsUnreadable) {
    ConfigDocument::Files files;
    files.userConfiguration = readText(kSampleDir / "UserConfiguration.xml");
    files.irProto = readBytes(kSampleDir / "IrProto.bin");
    files.ssIr = readBytes(kSampleDir / "SsIr.bin");
    ASSERT_GT(files.irProto.size(), 8U);
    files.irProto.back() ^= 0xFFU; // CRC не сходится: таблица протоколов не разбирается
    auto document = ConfigDocument::fromFiles(files, "broken IrProto");
    ASSERT_TRUE(document) << document.error().message;

    const auto stored = document->setProtocolCommand(kTv, "Bench", "NEC", 0x04, 0x08);

    ASSERT_TRUE(stored) << stored.error().message;
    EXPECT_FALSE(*stored); // false — сигналом, а не протоколом
    const auto* command = document->model().findDevice(kTv)->findCommand("Bench");
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->protocol, -1);
    const auto signal = document->commandSignal(kTv, "Bench");
    ASSERT_TRUE(signal);
    const auto decoded = harmony::ir::decode(*signal);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(decoded->protocol, "NEC");
    EXPECT_EQ(decoded->command, 0x08U);
}

/// Та же команда в исправном документе ложится протоколом: тест выше проверяет именно запасной путь.
TEST(ProtocolCommands, StoredAsProtocolWhenIrProtoIsReadable) {
    auto document = ConfigDocument::open(kSampleDir);
    ASSERT_TRUE(document) << document.error().message;
    const auto stored = document->setProtocolCommand(kTv, "Bench", "NEC", 0x04, 0x08);
    ASSERT_TRUE(stored) << stored.error().message;
    EXPECT_TRUE(*stored);
    EXPECT_GE(document->model().findDevice(kTv)->findCommand("Bench")->protocol, 0);
}
