/**
 * @file projectJsonTest.cpp
 * @brief P2: проект в JSON — модель конфигурации без потерь.
 *
 * Ожидания следуют из конструкции модели (правило 19): каждый круг сравнивает модель с ней
 * самой, а не с числами из чужого файла. Настоящие файлы проверяются, если они есть на машине
 * (`backup/`), иначе тест пропускается.
 */

#include "dumpFiles.h"
#include "formatFixtures.h"

#include "harmony/core/formats/projectJson.h"
#include "harmony/core/formats/remoteCapture.h"
#include "harmony/core/formats/userConfiguration.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <string>

using harmony::formats::parseProjectConfig;
using harmony::formats::parseUserConfiguration;
using harmony::formats::writeProjectConfig;

namespace {

harmony::model::ActionStep step(std::string target, std::string operation,
                                std::vector<harmony::model::Property> parameters) {
    harmony::model::ActionStep item;
    item.target = std::move(target);
    item.operation = std::move(operation);
    item.parameters = std::move(parameters);
    return item;
}

/// Модель со всеми полями: свойства, пользователь, контроллер, устройства, активности.
harmony::model::RemoteConfig model() {
    harmony::model::RemoteConfig config;
    config.properties = {{"version", "1.0"}, {"HarmonyTargetRemote", "900"}};
    config.protocolsHash = "0x8595F4FF";

    config.user.id = "9534329";
    config.user.properties = {{"LocaleId", "rus"}};
    config.user.firstName = "Иван";
    config.user.lastName = "Петров";
    config.user.presentation = true;

    harmony::model::DocumentController controller;
    controller.id = "0";
    controller.type = "Protocol Code";
    controller.manufacturer = "Logitech";
    controller.model = "Harmony 1000-ish";
    controller.properties = {{"X", "Y"}};
    controller.label = "Harmony 1000-ish";
    config.controllers.push_back(controller);

    harmony::model::Device device;
    device.id = "100";
    device.type = "Television";
    device.manufacturer = "LG";
    device.model = "55UK";
    device.label = "Телевизор";
    device.properties = {{"AlwaysOn", "false"}, {"ManualPower", "true"}};
    device.timing = {{"PressPreSilence", "500"}};
    device.controllerId = 0;
    device.hasChannelList = true;
    device.powerControlled = true;
    device.inputs = {"HDMI1", "AV"};

    harmony::model::DeviceState power;
    power.id = "Power";
    power.values = {"Off", "On"};
    power.delayMs = 8000;
    harmony::model::StateActionGroup discrete;
    discrete.name = "DiscreteActions";
    harmony::model::StateAction action;
    action.kind = "SetAction";
    action.value = "Off";
    action.steps.push_back(step("Device", "SendCommand",
                                {{"DeviceId", "100"}, {"Command", "PowerOff"}, {"Modifier", "Press"}}));
    discrete.actions.push_back(action);
    power.groups.push_back(discrete);
    device.states.push_back(power);

    harmony::model::NumericKeyboard numeric;
    numeric.fixedDigits = 0;
    numeric.sections = {"FirstDigit", "MiddleDigit"};
    numeric.keys.push_back({"FirstDigit", {1, step("Device", "SendCommand", {{"DeviceId", "100"}})}});
    numeric.keys.push_back({"MiddleDigit", {5, {}}});
    device.numeric = numeric;

    harmony::model::ControlGroup group;
    group.name = "Misc";
    harmony::model::Button key;
    key.name = "Power";
    key.label = "Питание";
    key.actionId = "100_PowerToggle_Hold";
    group.buttons.push_back(key);
    harmony::model::Button screen;
    screen.label = "DVR";
    screen.icon = "teletext_off";
    screen.position = 4;
    screen.actionId = "100_Text_Press";
    group.buttons.push_back(screen);
    device.controlGroups.push_back(group);

    harmony::model::Command command;
    command.name = "PowerToggle";
    command.protocol = 2;
    command.code = "0x00000000010001000300";
    command.fromDatabase = true;
    device.commands.push_back(command);
    harmony::model::Command sequence;
    sequence.name = "Number1";
    sequence.controllerId = 0;
    sequence.press = harmony::model::SequenceRef{0, 0};
    sequence.hold = harmony::model::SequenceRef{0, 1};
    device.commands.push_back(sequence);
    harmony::model::Command network;
    network.name = "OpenApp";
    network.transport = harmony::model::Transport::Network;
    network.protocolName = "HTTP";
    network.native = "GET /app";
    device.commands.push_back(network);
    config.devices.push_back(device);

    harmony::model::Activity activity;
    activity.id = "200";
    activity.type = "VirtualTelevisionN";
    activity.label = "Смотреть ТВ";
    activity.properties = {{"ControlGroup_Misc", "true"}};
    activity.roles.push_back({"DEFAULT", "100", true});
    activity.hasChannelList = true;
    activity.steps.push_back(step("Device", "SetValue",
                                  {{"DeviceId", "100"}, {"State", "Input"}, {"Value", "HDMI1"}}));
    activity.inputs = {{"100", "HDMI1"}};
    activity.powerOn.push_back("100");
    activity.powerOff.push_back("100");
    config.activities.push_back(activity);

    return config;
}

const std::filesystem::path kFixtures = std::filesystem::path(HARMONY_TEST_DATA_DIR) / "fixtures";

} // namespace

// Каждое поле модели переживает запись и чтение: свойства, пользователь, контроллер, хеш,
// устройства (кнопки, состояния, цифры, команды, паузы) и активности (роли, шаги, питание).
TEST(ProjectJson, RoundTripKeepsTheWholeModel) {
    const harmony::model::RemoteConfig source = model();
    const std::string json = writeProjectConfig(source);
    const auto parsed = parseProjectConfig(json);
    ASSERT_TRUE(parsed) << parsed.error().message << "\n" << json;
    EXPECT_EQ(*parsed, source);
}

// Круг на фикстурах и на настоящем файле 900 (без `backup/` тест пропускается): XML → модель →
// JSON → модель даёт ту же модель.
TEST(ProjectJson, RoundTripKeepsFixturesAndRealFiles) {
    std::size_t checked = 0;
    for (const char* name : {"xml-unknown-target.xml", "xml-no-target.xml", "xml-empty-page.xml"}) {
        const auto config = parseUserConfiguration(harmony::test::readText(kFixtures / name));
        ASSERT_TRUE(config) << name << ": " << config.error().message;
        const auto parsed = parseProjectConfig(writeProjectConfig(*config));
        ASSERT_TRUE(parsed) << name << ": " << parsed.error().message;
        EXPECT_EQ(*parsed, *config) << name;
        ++checked;
    }

    const std::filesystem::path folder = std::filesystem::path(HARMONY_SOURCE_DIR) / "backup";
    std::error_code error;
    if (std::filesystem::exists(folder, error)) {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
            if (!entry.is_regular_file() || entry.path().filename() != "UserConfiguration.xml") {
                continue;
            }
            const auto config = parseUserConfiguration(harmony::test::readText(entry.path()));
            ASSERT_TRUE(config) << entry.path().string() << ": " << config.error().message;
            const auto parsed = parseProjectConfig(writeProjectConfig(*config));
            ASSERT_TRUE(parsed) << entry.path().string() << ": " << parsed.error().message;
            EXPECT_EQ(*parsed, *config) << entry.path().string();
            ++checked;
        }
    }
    EXPECT_GT(checked, 0U) << "нет ни фикстур, ни backup/";
}

// Проект хранит отключённые устройства и активности, выбранную модель и время сохранения.
// Готовый конфиг для пульта их не содержит — это `ConfigDocument::activeConfiguration()`
// (тест `NotSent.ProjectAndExportHaveDifferentContentsWithoutChangingTheProject`).
TEST(ProjectJson, KeepsDisabledElementsAndTarget) {
    harmony::model::RemoteConfig config = model();
    config.devices.front().notSent = true;
    config.activities.front().notSent = true;

    harmony::formats::RemoteCapture capture;
    capture.target = "1100";
    capture.config = config;
    capture.savedUtc = "2026-12-03T10:00:00Z";
    const auto json = harmony::formats::writeRemoteCapture(capture);
    ASSERT_TRUE(json) << json.error().message;
    const auto root = nlohmann::json::parse(*json);
    EXPECT_EQ(root["target"], "1100");
    EXPECT_EQ(root["config"]["devices"][0]["notSent"], true);
    EXPECT_EQ(root["config"]["activities"][0]["notSent"], true);

    const auto parsed = harmony::formats::parseRemoteCapture(*json);
    ASSERT_TRUE(parsed) << parsed.error().message;
    ASSERT_TRUE(parsed->config);
    EXPECT_TRUE(parsed->config->devices.front().notSent);
    EXPECT_TRUE(parsed->config->activities.front().notSent);
    EXPECT_EQ(parsed->target, "1100");
    EXPECT_EQ(parsed->savedUtc, "2026-12-03T10:00:00Z");
    EXPECT_TRUE(parsed->data.empty());
}

// Испорченный JSON называется ошибкой формата, а не тихо превращается в пустую модель.
TEST(ProjectJson, RejectsBrokenJson) {
    EXPECT_EQ(parseProjectConfig("not json").error().code, harmony::ErrorCode::Format);
    EXPECT_EQ(parseProjectConfig("[]").error().code, harmony::ErrorCode::Format);
    EXPECT_EQ(parseProjectConfig(R"({"devices":[{"commands":[{"transport":"warp"}]}]})").error().code,
              harmony::ErrorCode::Format);
}
