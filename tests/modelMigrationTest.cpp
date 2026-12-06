/**
 * @file modelMigrationTest.cpp
 * @brief X4: перенос устройств, активностей и назначений. Тесты утверждают решения
 *        программы: ссылки остаются на те же устройства и команды, раскладка
 *        пересобирается по возможностям цели, непредставимое показывается с причиной,
 *        а не теряется молча.
 */

#include "harmony/core/keyMapping.h"
#include "harmony/core/modelInfo.h"
#include "harmony/core/modelKeys.h"
#include "harmony/core/modelMigration.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

namespace {

using harmony::MigrationKind;
using harmony::MigrationOutcome;
using harmony::model::Activity;
using harmony::model::Button;
using harmony::model::Command;
using harmony::model::ControlGroup;
using harmony::model::Device;
using harmony::model::DeviceState;
using harmony::model::RemoteConfig;
using harmony::ScreenCell;

ScreenCell cell(const std::string& screen, const std::string& key, int position, bool fixed,
                const std::string& physicalKey = {}) {
    return ScreenCell{screen, key, position, fixed, physicalKey};
}

/// Кнопка: name — физическая клавиша; пусто — экранная (тогда имя даёт подпись).
Button button(std::string name, std::string label, int position, std::string actionId,
             std::string icon = {}) {
    return Button{.name = std::move(name), .label = std::move(label), .icon = std::move(icon),
                  .position = position, .actionId = std::move(actionId)};
}

/// Команда источника: у 900 она описана протоколом и кодом.
Command sourceCommand(std::string name, int protocol, std::string code) {
    return Command{.name = std::move(name),
                   .transport = harmony::model::Transport::Ir,
                   .protocol = protocol,
                   .code = std::move(code),
                   .protocolName = {},
                   .native = {},
                   .fromDatabase = false,
                   .controllerId = 0,
                   .press = std::nullopt,
                   .hold = std::nullopt,
                   .disabledFor = {}};
}

/// Результат X2: ссылки цели или предупреждение, если перенести было нечего.
harmony::MigratedCommand migratedCommand(std::string name,
                                         std::optional<harmony::model::SequenceRef> press,
                                         std::optional<harmony::model::SequenceRef> hold,
                                         std::vector<std::string> warnings = {}) {
    return harmony::MigratedCommand{.name = std::move(name),
                                    .sequence = {},
                                    .press = press,
                                    .hold = hold,
                                    .warnings = std::move(warnings)};
}

Activity activity(std::string id, std::string type, std::string label,
                  std::vector<std::pair<std::string, std::string>> inputs = {}) {
    Activity item;
    item.id = std::move(id);
    item.type = std::move(type);
    item.label = std::move(label);
    item.inputs = std::move(inputs);
    return item;
}

/*
 * Источник (900): два устройства и две активности. Кнопка «Power» у цели есть как
 * физическая клавиша, «DVR» — нет, но для неё есть ячейка экрана; «Exit» — нет ни
 * клавиши, ни свободного места, и значок её не знает целевое семейство.
 */
RemoteConfig sourceConfig() {
    Device tv;
    tv.id = "tv";
    tv.type = "Television";
    tv.manufacturer = "Panasonic";
    tv.model = "TX-PR50ST30";
    tv.label = "ТВ";
    // Свойства и состояния — как их хранит файл: имена, значения, задержка в миллисекундах.
    tv.properties = {{"AlwaysOn", "false"}};
    tv.states = {harmony::model::DeviceState{.id = "Power", .values = {"Off", "On"},
                                             .delayMs = 8000,
                                             .groups = {{.name = "DiscreteActions", .actions = {{
                                                 .kind = "SetAction", .value = "Off",
                                                 .steps = {{.target = "Device",
                                                           .operation = "SendCommand",
                                                           .parameters = {{"DeviceId", "tv"},
                                                                        {"Command", "PowerOff"},
                                                                        {"Modifier", "Press"}}}}}}}
                                             }},
                 harmony::model::DeviceState{.id = "Input", .values = {"HDMI1"},
                                             .delayMs = std::nullopt, .groups = {}}};
    tv.controllerId = 0;
    tv.numeric = harmony::model::NumericKeyboard{.fixedDigits = 0, .sections = {"FirstDigit"},
        .keys = {{"FirstDigit", harmony::model::NumericKey{.value = 1, .step = {
            .target = "Device", .operation = "SendCommand",
            .parameters = {{"DeviceId", "tv"}, {"Command", "1"}, {"Modifier", "Press"}}}}}}};
    tv.inputs = {"HDMI1"};
    tv.powerControlled = true;
    tv.commands = {sourceCommand("PowerToggle", 1, "0x0100"), sourceCommand("DVR", 1, "0x0101")};
    tv.controlGroups = {ControlGroup{.name = "Misc", .buttons = {
        button("Power", "Питание", 0, "tv_PowerToggle_Hold"),
        button("DVR", "DVR", 3, "tv_DVR_Hold"),
        button("Exit", "Exit", 4, "tv_DVR_Hold", "not_a_known_icon")}}};

    Device rx;
    rx.id = "rx";
    rx.type = "Receiver";
    rx.label = "AV";
    rx.commands = {sourceCommand("VolumeUp", 2, "0x0200")};
    rx.controlGroups = {ControlGroup{.name = "Misc",
                                     .buttons = {button("VolumeUp", "Громкость", 1,
                                                         "rx_VolumeUp_Hold")}}};

    RemoteConfig config;
    config.devices = {tv, rx};
    config.activities = {activity("-1", "PowerOff", "Выключено"),
                         activity("act1", "VirtualTelevisionN", "ТВ + AV", {{"tv", "HDMI1"}})};
    config.activities[1].roles = {{"DEFAULT", "tv"}, {"VOLUME", "rx"}};
    config.activities[1].powerOn = {"tv", "rx"};
    config.activities[1].properties = {{"PowerOffUnusedDevices", "True"}};
    config.activities[1].steps = {harmony::model::ActionStep{
        .target = "Device", .operation = "SetValue",
        .parameters = {{"DeviceId", "tv"}, {"State", "Input"}, {"Value", "HDMI1"}}},
        harmony::model::ActionStep{
            .target = "Device", .operation = "SendCommand",
            .parameters = {{"DeviceId", "tv"}, {"Command", "PowerToggle"},
                           {"Modifier", "Press"}}}};
    config.activities[1].controlGroups = {
        ControlGroup{.name = "Transport",
                     .buttons = {button("VolumeUp", "Громкость", 1, "rx_VolumeUp_Hold")}}};
    return config;
}

harmony::ModelKeys targetKeys(std::vector<harmony::ModelKey> keys) {
    harmony::ModelKeys result;
    result.keys = std::move(keys);
    result.complete = true;
    return result;
}

/*
 * Результат X2 для этого источника: у PowerToggle и VolumeUp ссылки цели есть,
 * у DVR копировать было нечего — предупреждение и ни одной ссылки.
 */
std::vector<harmony::MigratedDeviceCommands> migratedCommands() {
    std::vector<harmony::MigratedDeviceCommands> byDevice;
    byDevice.push_back({"tv",
                        {migratedCommand("PowerToggle", harmony::model::SequenceRef{0, 0},
                                         harmony::model::SequenceRef{0, 0}),
                         migratedCommand("DVR", std::nullopt, std::nullopt,
                                         {"cannot copy shared repeat"})},
                        });
    byDevice.push_back({"rx", {migratedCommand("VolumeUp", harmony::model::SequenceRef{1, 0},
                                               harmony::model::SequenceRef{1, 0})}});
    return byDevice;
}

const Button* findButton(const RemoteConfig& config, const std::string& name) {
    for (const auto& device : config.devices) {
        for (const auto& group : device.controlGroups) {
            for (const auto& item : group.buttons) {
                if (item.name == name || item.label == name) {
                    return &item;
                }
            }
        }
    }
    for (const auto& activity : config.activities) {
        for (const auto& group : activity.controlGroups) {
            for (const auto& item : group.buttons) {
                if (item.name == name || item.label == name) {
                    return &item;
                }
            }
        }
    }
    return nullptr;
}

std::vector<const Button*> findButtons(const RemoteConfig& config, const std::string& name) {
    std::vector<const Button*> found;
    for (const auto& device : config.devices) {
        for (const auto& group : device.controlGroups) {
            for (const auto& item : group.buttons) {
                if (item.name == name || item.label == name) {
                    found.push_back(&item);
                }
            }
        }
    }
    for (const auto& activity : config.activities) {
        for (const auto& group : activity.controlGroups) {
            for (const auto& item : group.buttons) {
                if (item.name == name || item.label == name) {
                    found.push_back(&item);
                }
            }
        }
    }
    return found;
}

std::string propertyOf(const Activity& activity, const std::string& name) {
    for (const auto& [key, value] : activity.properties) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

} // namespace

// Писатель цели: команда Device Sequence — ссылка на последовательность цели,
// а не числа источника; физическая клавиша остаётся именованной, экранная кнопка —
// подпись и позиция ячейки цели. Команда без переносимого сигнала не получает ссылку:
// её показывает отчёт.
TEST(ModelMigration, WritesTargetCommandDataAndScreenPositions) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> cells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                             cells, {}, migratedCommands());
    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("1100"));

    const auto press = xml.find("<Press><DeviceIndex>0</DeviceIndex>");
    const auto hold = xml.find("<Hold><DeviceIndex>0</DeviceIndex>");
    ASSERT_NE(press, std::string::npos) << xml;
    ASSERT_NE(hold, std::string::npos) << xml;
    EXPECT_NE(xml.find("<SequenceIndex>0</SequenceIndex>", press), std::string::npos) << xml;
    EXPECT_NE(xml.find("<SequenceIndex>0</SequenceIndex>", hold), std::string::npos) << xml;
    EXPECT_EQ(xml.find("<Protocol>"), std::string::npos)
        << "номера протокола и кода источника не переносятся";

    // Физическая клавиша остаётся физической: имя без позиции, как пишет 1100.
    EXPECT_NE(xml.find("<Button name=\"Power\"><Label>Питание</Label>"
                       "<ActionId>tv_PowerToggle_Hold</ActionId></Button>"),
              std::string::npos) << xml;
    EXPECT_NE(xml.find("<Button><Label>DVR</Label><Position>3</Position>"), std::string::npos)
        << xml;
    EXPECT_NE(xml.find("ActionId>tv_DVR_Hold"), std::string::npos)
        << "кнопка осталась, хотя перенести сигнал было нечего";

    const auto dvrCommand = xml.find("<Command><Name>DVR</Name>");
    ASSERT_NE(dvrCommand, std::string::npos) << "команда остаётся в конфигурации";
    EXPECT_EQ(xml.substr(dvrCommand, 200).find("<DeviceIndex>"), std::string::npos)
        << "ссылка не выдумывается: последовательности для неё нет";
}

// Свойства устройства, его состояния и задержку писатель цели пишет так, как их хранит
// файл: поля модели есть, перенос их не теряет. Порядок элементов — как в файле целевого
// семейства: <Properties> перед <Presentation>, <States> после неё.
TEST(ModelMigration, CarriesDevicePropertiesStatesAndDelay) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                              deviceCells, {}, migratedCommands());

    const auto* tv = result.target.findDevice("tv");
    ASSERT_NE(tv, nullptr);
    EXPECT_EQ(tv->properties, sourceConfig().devices[0].properties)
        << "свойства устройства переносятся";
    EXPECT_EQ(tv->states, sourceConfig().devices[0].states)
        << "состояния и задержка переносятся";

    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("1100"));
    const auto properties =
        xml.find("<Properties><Property name=\"AlwaysOn\">false</Property></Properties>");
    const auto presentation = xml.find("<Presentation><Label>ТВ</Label>");
    const auto states = xml.find("<State><Id>Power</Id><Value>Off</Value><Value>On</Value>"
                                 "<Delay>8000</Delay>");
    ASSERT_NE(properties, std::string::npos) << xml;
    ASSERT_NE(presentation, std::string::npos) << xml;
    ASSERT_NE(states, std::string::npos) << xml;
    EXPECT_LT(properties, presentation) << "порядок элементов — как в файле 1100";

    // Состояние без задержки пишется без <Delay>: файл 1100 такие состояния тоже хранит.
    EXPECT_NE(xml.find("<State><Id>Input</Id><Value>HDMI1</Value></State>"), std::string::npos)
        << xml;

    // Свойства активности — то же: имена и значения как в источнике.
    EXPECT_NE(xml.find("<Property name=\"PowerOffUnusedDevices\">True</Property>"), std::string::npos)
        << xml;
}

// Паузы устройства — свойства блока <Commands>, а не самого устройства: по ним пульт
// считает время между одиночным нажатием и повторами удержания. Переносятся как
// записаны и пишутся первыми внутри <Commands>, как в файле пульта.
TEST(ModelMigration, CarriesThePausePropertiesOfTheCommandsBlock) {
    auto source = sourceConfig();
    source.devices[0].timing = {{"PressPreSilence", "70"}, {"HoldInterKey", "100"}};

    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(source, harmony::modelInfo("1100"), keys,
                                              deviceCells, {}, migratedCommands());

    const auto* tv = result.target.findDevice("tv");
    ASSERT_NE(tv, nullptr);
    EXPECT_EQ(tv->timing, source.devices[0].timing) << "паузы переносятся";

    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("1100"));
    const auto commands = xml.find("<Commands>");
    const auto properties = xml.find("<Properties><Property name=\"PressPreSilence\">70</Property>"
                                     "<Property name=\"HoldInterKey\">100</Property></Properties>");
    ASSERT_NE(commands, std::string::npos) << xml;
    ASSERT_NE(properties, std::string::npos) << "паузы не перенесены" << xml;
    EXPECT_EQ(properties, commands + 10) << "свойства блока — первыми в <Commands>" << xml;
}

// Роль пишется с пустым <Presentation>: так записана каждая роль в файле пульта.
TEST(ModelMigration, WritesTheRolePresentationLikeTheRemoteFile) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile},
                                  {"VolumeUp", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                             deviceCells, {}, migratedCommands());

    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("1100"));
    EXPECT_NE(xml.find("<Role><Name>DEFAULT</Name><DeviceId>tv</DeviceId><Presentation"),
              std::string::npos) << xml;
    EXPECT_NE(xml.find("<Role><Name>VOLUME</Name><DeviceId>rx</DeviceId><Presentation"),
              std::string::npos) << xml;
}

// Действия переходов состояний и цифры переносятся как записано: шаг остаётся тем же
// устройством и той же командой, потому что id устройств и имена команд в переносе не
// меняются. Порядок элементов внутри <Device> — как в файле 1100: Model, ControllerId,
// Properties, Presentation, States, Numeric, Commands.
TEST(ModelMigration, CarriesStateActionsNumericKeysAndDeviceControllerId) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                              deviceCells, {}, migratedCommands());

    const auto* tv = result.target.findDevice("tv");
    ASSERT_NE(tv, nullptr);
    EXPECT_EQ(tv->states, sourceConfig().devices[0].states) << "действия переходов переносятся";
    EXPECT_EQ(tv->numeric, sourceConfig().devices[0].numeric) << "цифры переносятся";
    EXPECT_EQ(tv->controllerId, sourceConfig().devices[0].controllerId);

    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("1100"));
    const auto controller = xml.find("<ControllerId>0</ControllerId><Properties>");
    const auto action = xml.find("<DiscreteActions><SetAction><Action><Target>Device</Target>"
                                 "<Operation><Name>SendCommand</Name>"
                                 "<Parameter name=\"DeviceId\">tv</Parameter>"
                                 "<Parameter name=\"Command\">PowerOff</Parameter>"
                                 "<Parameter name=\"Modifier\">Press</Parameter></Operation></Action>"
                                 "<Name>Off</Name></SetAction></DiscreteActions>");
    const auto numeric = xml.find("<Numeric><FixedDigits>0</FixedDigits><FirstDigit>"
                                  "<Digit value=\"1\"><Action><Target>Device</Target>"
                                  "<Operation><Name>SendCommand</Name>"
                                  "<Parameter name=\"DeviceId\">tv</Parameter>"
                                  "<Parameter name=\"Command\">1</Parameter>"
                                  "<Parameter name=\"Modifier\">Press</Parameter></Operation></Action>"
                                  "</Digit></FirstDigit></Numeric>");
    ASSERT_NE(controller, std::string::npos) << xml;
    ASSERT_NE(action, std::string::npos) << xml;
    ASSERT_NE(numeric, std::string::npos) << xml;
    const auto commands = xml.find("<Commands>");
    EXPECT_LT(action, numeric) << "Numeric — после States, как в файле 1100";
    EXPECT_LT(numeric, commands) << "Numeric — до Commands, как в файле 1100";

    // Устройство без <ControllerId> в источнике: писатель ставит id единственного
    // контроллера цели — в настоящем файле 1100 он 0 у каждого устройства.
    EXPECT_NE(xml.find("<Model></Model><ControllerId>0</ControllerId>"), std::string::npos) << xml;
}

// Семейство источника ControllerId устройства не хранит: у целевой модели Protocol Code
// такой строки в файле нет, и писатель её не добавляет.
TEST(ModelMigration, WritesDeviceControllerIdOnlyForDeviceSequenceTargets) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("900"), keys,
                                              deviceCells, {}, migratedCommands());
    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("900"));
    EXPECT_EQ(xml.find("<ControllerId>"), std::string::npos) << xml;
}

// Шаг запуска активности переносится как записано: на новом пульте активность делает то
// же, а не только переключает вход.
TEST(ModelMigration, CarriesActivitySteps) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> activityCells{cell("activity", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                              {}, activityCells, migratedCommands());

    const auto* activity = result.target.findActivity("act1");
    ASSERT_NE(activity, nullptr);
    EXPECT_EQ(activity->steps.size(), 2U) << "шаги активности переносятся";

    const std::string xml = harmony::migratedModelXml(result, harmony::modelInfo("1100"));
    EXPECT_NE(xml.find("<EnterActions><Action><Target>Device</Target>"
                       "<Operation><Name>SetValue</Name>"
                       "<Parameter name=\"DeviceId\">tv</Parameter>"
                       "<Parameter name=\"State\">Input</Parameter>"
                       "<Parameter name=\"Value\">HDMI1</Parameter></Operation></Action>"),
              std::string::npos) << xml;
    EXPECT_NE(xml.find("<Action><Target>Device</Target><Operation><Name>SendCommand</Name>"
                       "<Parameter name=\"DeviceId\">tv</Parameter>"
                       "<Parameter name=\"Command\">PowerToggle</Parameter>"
                       "<Parameter name=\"Modifier\">Press</Parameter></Operation></Action>"),
              std::string::npos) << xml;
}

TEST(ModelMigration, KeepsActivitiesAndDeviceReferences) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile},
                                  {"VolumeUp", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                             deviceCells, {}, migratedCommands());

    ASSERT_EQ(result.target.devices.size(), 2U);
    EXPECT_EQ(result.target.devices[0].id, "tv") << "порядок устройств — как в источнике";
    EXPECT_EQ(result.target.devices[0].label, "ТВ");
    EXPECT_EQ(result.target.devices[1].id, "rx");

    const auto* activity = result.target.findActivity("act1");
    ASSERT_NE(activity, nullptr);
    EXPECT_EQ(activity->label, "ТВ + AV");
    EXPECT_EQ(activity->roleDevice("DEFAULT"), "tv");
    EXPECT_EQ(activity->roleDevice("VOLUME"), "rx");
    EXPECT_TRUE(activity->usesDevice("rx"));
    EXPECT_EQ(activity->inputs,
              (std::vector<std::pair<std::string, std::string>>{{"tv", "HDMI1"}}))
        << "вход активности переносится";

    // Кнопка ссылается на ту же команду того же устройства.
    const Button* power = findButton(result.target, "Power");
    ASSERT_NE(power, nullptr);
    EXPECT_EQ(power->actionId, "tv_PowerToggle_Hold");

    // Команда несёт ссылки цели, которые дал X2.
    const auto* tv = result.target.findDevice("tv");
    ASSERT_NE(tv, nullptr);
    const auto* carried = tv->findCommand("PowerToggle");
    ASSERT_NE(carried, nullptr);
    EXPECT_TRUE(carried->press.has_value());
    EXPECT_EQ(carried->press->device, 0);
    EXPECT_EQ(carried->press->sequence, 0);
}

// Имени нет как клавиши у цели — кнопка становится экранной с тем же именем.
// Именованная кнопка получает место, следующие кнопки используют следующие страницы.
TEST(ModelMigration, ReportsMissingKeysAndScreenChanges) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 0, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                             deviceCells, {}, migratedCommands());

    const auto* dvr = result.report.find("DVR", MigrationKind::Button);
    ASSERT_NE(dvr, nullptr) << "перенос кнопки на экран не показан";
    EXPECT_EQ(dvr->outcome, MigrationOutcome::Converted);
    EXPECT_NE(dvr->reason.find("position 0"), std::string::npos) << dvr->reason;

    const Button* placed = findButton(result.target, "DVR");
    ASSERT_NE(placed, nullptr) << "кнопка не потеряна";
    EXPECT_TRUE(placed->name.empty()) << "у цели такой клавиши нет — кнопка экранная";
    EXPECT_EQ(placed->position, 0);

    const auto* exit = result.report.find("Exit", MigrationKind::Button);
    ASSERT_NE(exit, nullptr) << "кнопка не потеряна молча";
    EXPECT_EQ(exit->outcome, MigrationOutcome::Converted);

    const Button* exitButton = findButton(result.target, "Exit");
    ASSERT_NE(exitButton, nullptr) << "кнопка не потеряна молча";
    EXPECT_EQ(exitButton->position, 1);
    EXPECT_FALSE(result.report.converted().empty());
}

TEST(ModelMigration, UsesNativeActivityGroupsAndUniquePagedDevicePositions) {
    RemoteConfig source = sourceConfig();
    const auto assignments = std::vector<Button>{
        button("Number1", "", 0, "tv_DVR_Hold"),
        button("Play", "", 0, "tv_DVR_Hold"),
        button("Menu", "", 0, "tv_DVR_Hold"),
    };
    const auto tiles = std::vector<Button>{
        button("", "First", 0, "tv_DVR_Hold"),
        button("", "Second", 1, "tv_DVR_Hold"),
    };
    source.devices.front().controlGroups = {{"HardButtons", assignments}, {"Misc", tiles}};
    source.activities.back().controlGroups = {{"HardButtons", assignments}, {"Misc", tiles}};
    const std::vector<harmony::ScreenCell> cells{
        cell("keypad", "Number1", 0, true),
        cell("transport", "Play", 0, true),
        cell("activity", "Menu", 0, false),
        cell("devices", "Menu", 0, false),
    };
    const auto model = harmony::modelInfo("1100");
    const auto result = harmony::migrateModel(source, model, targetKeys({}),
                                              cells, cells, migratedCommands());
    const auto& groups = result.target.devices.front().controlGroups;
    ASSERT_EQ(groups.size(), 1U);
    EXPECT_EQ(groups.front().name, "Misc");
    ASSERT_EQ(groups.front().buttons.size(), 5U);
    std::set<int> positions;
    for (const auto& tile : groups.front().buttons) {
        EXPECT_TRUE(tile.name.empty());
        positions.insert(tile.position);
    }
    EXPECT_EQ(positions, (std::set<int>{0, 1, 2, 3, 4}));

    const auto xml = harmony::migratedModelXml(result, model);
    EXPECT_NE(xml.find("<ControlGroup name=\"Numbers\"><Button name=\"Number1\">"),
              std::string::npos);
    EXPECT_NE(xml.find("<ControlGroup name=\"Transport\"><Button name=\"Play\">"),
              std::string::npos);
}

// Кнопка на боковой клавише страницы пишется именем клавиши, а не позицией: такую клетку
// нажимают клавишей на корпусе. Настоящий config Logitech для 1100 (skin 63) пишет её внутри
// группы страницы; без имени кнопка становится рисуемой клеткой, и нажатие клавиши на пульте
// ничего не делает — это измерено 30.11.
TEST(ModelMigration, SideKeyOfThePageKeepsItsKeyName) {
    RemoteConfig source = sourceConfig();
    source.activities.back().controlGroups = {
        {"Misc", {button("SideBarRight2", "Меню", 0, "tv_DVR_Hold")}}};
    const std::vector<harmony::ScreenCell> cells{cell("command", "", 2, true, "SoftRight2")};
    const auto model = harmony::modelInfo("1100");
    const auto result = harmony::migrateModel(source, model, targetKeys({}), cells, cells,
                                              migratedCommands());

    const auto& groups = result.target.activities.back().controlGroups;
    ASSERT_EQ(groups.size(), 1U);
    EXPECT_EQ(groups.front().name, "Misc");
    ASSERT_EQ(groups.front().buttons.size(), 1U);
    const auto& placed = groups.front().buttons.front();
    EXPECT_EQ(placed.name, "SoftRight2") << "имя клавиши сохранено: канал словаря, не alias-строка";

    const auto* item = result.report.find("SideBarRight2", MigrationKind::Button);
    ASSERT_NE(item, nullptr) << "кнопка не потеряна молча";
    EXPECT_EQ(item->outcome, MigrationOutcome::Converted);
    EXPECT_NE(item->reason.find("side key SoftRight2"), std::string::npos) << item->reason;

    const auto xml = harmony::migratedModelXml(result, model);
    EXPECT_NE(xml.find("<ControlGroup name=\"Misc\"><Button name=\"SoftRight2\">"),
              std::string::npos);
}

// Назначение боковой клавиши у активности одно, а страниц у активности несколько: config 1100
// (skin 63) пишет её первой кнопкой в каждой группе страницы, где есть кнопки. `HardButtons` —
// группа физических клавиш без клеток экрана, там боковой клавиши нет.
TEST(ModelMigration, SideKeyIsWrittenInEveryPageGroupOfTheActivity) {
    RemoteConfig source = sourceConfig();
    source.activities.back().controlGroups = {{"Misc", {
        button("", "Первая", 0, "tv_DVR_Hold"),
        button("Play", "", 0, "tv_DVR_Hold"),
        button("Guide", "", 0, "tv_DVR_Hold"),
    }}};
    const std::vector<harmony::ScreenCell> cells{
        cell("transport", "Play", 1, true),
        cell("transport", "Guide", 4, true, "SoftRight2"),
    };
    const auto model = harmony::modelInfo("1100");
    const auto result = harmony::migrateModel(source, model, targetKeys({}), cells, cells,
                                              migratedCommands());

    const auto& groups = result.target.activities.back().controlGroups;
    ASSERT_EQ(groups.size(), 2U);
    for (const auto& group : groups) {
        ASSERT_FALSE(group.buttons.empty()) << group.name;
        EXPECT_EQ(group.buttons.front().name, "SoftRight2") << group.name;
    }

    const auto* item = result.report.find("Guide", MigrationKind::Button);
    ASSERT_NE(item, nullptr);
    EXPECT_NE(item->reason.find("side key SoftRight2"), std::string::npos) << item->reason;
}

// Имя страницы источника сохраняется: писатель не придумывает имя группы. Config 1100
// (skin 63) хранит страницы именами групп, и боковая клавиша пишется в каждой из них.
TEST(ModelMigration, KeepsTheSourcePageGroupNameOfTheActivity) {
    RemoteConfig source = sourceConfig();
    source.activities.back().controlGroups = {
        {"Discs", {button("Guide", "", 0, "tv_DVR_Hold")}},
        {"Misc", {button("", "Первая", 0, "tv_DVR_Hold")}},
    };
    const std::vector<harmony::ScreenCell> cells{cell("command", "Guide", 4, true, "SoftRight2")};
    const auto model = harmony::modelInfo("1100");
    const auto result = harmony::migrateModel(source, model, targetKeys({}), cells, cells,
                                              migratedCommands());

    const auto& groups = result.target.activities.back().controlGroups;
    ASSERT_EQ(groups.size(), 2U);
    EXPECT_EQ(groups.front().name, "Discs") << "имя страницы источника сохранено";
    for (const auto& group : groups) {
        EXPECT_EQ(group.buttons.front().name, "SoftRight2") << group.name;
    }
}

// Кнопка без имени экрана не попадает в группу физических клавиш: `HardButtons` — это клавиши,
// и позиционной кнопки там нет. Кнопка экрана пишется в группу страницы.
TEST(ModelMigration, ScreenButtonFromTheHardGroupGoesToThePageGroup) {
    RemoteConfig source = sourceConfig();
    source.activities.back().controlGroups = {{"HardButtons", {button("", "Green", 1, "tv_DVR_Hold")}}};
    const auto model = harmony::modelInfo("1100");
    const auto result = harmony::migrateModel(source, model, targetKeys({}), {}, {},
                                              migratedCommands());

    const auto& groups = result.target.activities.back().controlGroups;
    ASSERT_EQ(groups.size(), 1U);
    EXPECT_EQ(groups.front().name, "Misc");
    ASSERT_EQ(groups.front().buttons.size(), 1U);
    EXPECT_TRUE(groups.front().buttons.front().name.empty());
}

// Фиксированное имя не выбирает одно целевое место: если у имени несколько
// фиксированных целевых ячеек, отчёт и целевая конфигурация показывают все места.
TEST(ModelMigration, FixedNameCopiesToMultipleFixedTargetPlaces) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> cells{
        cell("command", "Menu", 4, true),
        cell("command", "Menu", 7, true),
    };

    harmony::model::Device tv;
    tv.id = "tv";
    tv.label = "ТВ";
    tv.commands = {sourceCommand("DVR", 1, "0x0101")};
    tv.controlGroups = {harmony::model::ControlGroup{
        .name = "Misc", .buttons = {button("Menu", "Menu", 1, "tv_DVR_Hold")}}};

    harmony::model::RemoteConfig source;
    source.devices = {tv};

    const auto result = harmony::migrateModel(source, harmony::modelInfo("1100"), keys,
                                             cells, {}, migratedCommands());

    const auto buttons = findButtons(result.target, "Menu");
    ASSERT_EQ(buttons.size(), 2U);
    EXPECT_TRUE(buttons[0]->name.empty()) << "у цели такой физической клавиши нет";
    EXPECT_EQ(buttons[0]->position, 4);
    EXPECT_EQ(buttons[1]->position, 7);
    EXPECT_EQ(buttons[0]->actionId, "tv_DVR_Hold") << "один шаг действия не теряется";
    EXPECT_EQ(buttons[1]->actionId, "tv_DVR_Hold");

    const auto* report = result.report.find("Menu", MigrationKind::Button);
    ASSERT_NE(report, nullptr);
    EXPECT_EQ(report->outcome, MigrationOutcome::Converted);
    EXPECT_NE(report->reason.find("4"), std::string::npos) << report->reason;
    EXPECT_NE(report->reason.find("7"), std::string::npos) << report->reason;
}

// Непредставимое показывается с причиной: команда без переносимого сигнала и значок,
// которого нет у целевого семейства, не исчезают незаметно.
TEST(ModelMigration, DoesNotSilentlyDropUnsupportedData) {
    const auto keys = targetKeys({{"Power", std::nullopt, harmony::KeySource::Profile}});
    const std::vector<harmony::ScreenCell> deviceCells{cell("devices", "DVR", 3, false)};
    const auto result = harmony::migrateModel(sourceConfig(), harmony::modelInfo("1100"), keys,
                                             deviceCells, {}, migratedCommands());

    ASSERT_FALSE(result.report.reported().empty());

    const auto* command = result.report.find("DVR", MigrationKind::Command);
    ASSERT_NE(command, nullptr) << "команда без переносимого сигнала должна быть показана";
    EXPECT_EQ(command->outcome, MigrationOutcome::Reported);
    EXPECT_TRUE(command->blocks) << "файл с потерями не получает статус готового к записи";

    const auto* icon = result.report.find("not_a_known_icon", MigrationKind::Icon);
    ASSERT_NE(icon, nullptr) << "значок, которого нет у цели, показывается отдельно";
    EXPECT_EQ(icon->outcome, MigrationOutcome::Reported);

    // Ничего не убрано молча: кнопки остаются на месте.
    ASSERT_NE(result.target.findDevice("tv"), nullptr);
    const Button* exitButton = findButton(result.target, "Exit");
    ASSERT_NE(exitButton, nullptr);
    EXPECT_TRUE(exitButton->icon.empty());
    EXPECT_NE(findButton(result.target, "DVR"), nullptr);
    EXPECT_TRUE(result.report.blocksExport());
}

// Страница показывает кнопки только когда у неё есть своё свойство. 1100 включает каждую
// страницу отдельно (замер 30.11 по реальному config), поэтому перенос пишет свойство на
// каждую страницу активности, а два общих флага источника заменяет, а не теряет молча.
TEST(ModelMigration, WritesPagePropertyForEveryPageOfTheTargetModel) {
    const auto model = harmony::modelInfo("1100");
    auto source = sourceConfig();
    source.activities[1].properties = {{"PowerOffUnusedDevices", "True"},
                                       {"ControlGroup_Hard Buttons", "True"},
                                       {"ControlGroup_Soft Buttons", "True"}};
    const auto result = harmony::migrateModel(source, model, targetKeys({}), {}, {},
                                              migratedCommands());

    const auto& activity = result.target.activities[1];
    ASSERT_FALSE(activity.controlGroups.empty()) << "страница активности осталась";
    const std::string page = activity.controlGroups.front().name;
    EXPECT_EQ(propertyOf(activity, "ControlGroup_" + page), "True")
        << "страница с кнопками не включена — пульт показывает пустую страницу";
    EXPECT_TRUE(propertyOf(activity, "ControlGroup_Soft Buttons").empty())
        << "флаг источника заменён, а не перенесён";

    const auto* item = result.report.find("ТВ + AV", MigrationKind::Activity);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->outcome, MigrationOutcome::Converted);
    EXPECT_NE(item->reason.find(page), std::string::npos) << item->reason;

    const auto xml = harmony::migratedModelXml(result, model);
    EXPECT_NE(xml.find("<Property name=\"ControlGroup_" + page + "\">True</Property>"),
              std::string::npos) << xml;
    EXPECT_EQ(xml.find("ControlGroup_Soft Buttons"), std::string::npos) << xml;
}

// 900 включает страницы двумя общими флагами: на неё свойства источника остаются как есть,
// потому что целевое семейство читает именно их, а не постраничные.
TEST(ModelMigration, CarriesGenericPageFlagsForModelsThatUseThem) {
    const auto model = harmony::modelInfo("900");
    auto source = sourceConfig();
    source.activities[1].properties = {{"ControlGroup_Soft Buttons", "True"}};
    const auto result = harmony::migrateModel(source, model, targetKeys({}), {}, {},
                                              migratedCommands());

    const auto& activity = result.target.activities[1];
    EXPECT_EQ(propertyOf(activity, "ControlGroup_Soft Buttons"), "True");
    EXPECT_TRUE(propertyOf(activity, "ControlGroup_Transport").empty())
        << "постраничных свойств у 900 нет";

    const auto* item = result.report.find("ТВ + AV", MigrationKind::Activity);
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->outcome, MigrationOutcome::Carried);
}
