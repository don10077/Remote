/**
 * @file userConfigurationTest.cpp
 * @brief Тесты чтения UserConfiguration.xml: решения программы проверяются на XML, собранном в
 *        коде (правило 19). Настоящие байты проверяет тест через `dumpFiles.h`; без `dumps/` он
 *        пропускается.

 * Числа, привязанные к содержимому конкретного файла (число устройств, id, подписи), в тесте не
 * утверждаются: они следовали из чужой конфигурации, а не из решения программы.
 */

#include "dumpFiles.h"
#include "formatFixtures.h"

#include "harmony/core/formats/userConfiguration.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

using harmony::ErrorCode;
using harmony::formats::parseUserConfiguration;
using harmony::formats::readUserConfiguration;

namespace {

/// Минимальная конфигурация со всеми разбираемыми элементами.
constexpr const char* kSmallConfig = R"(<?xml version="1.0" encoding="UTF-8"?>
<Root>
  <Properties><Property name="version">1.0</Property></Properties>
  <User><Id>0</Id></User>
  <Device>
    <Id>100</Id><Type>Television</Type><Manufacturer>LG</Manufacturer><Model>55UK</Model>
    <ControllerId>0</ControllerId>
    <Properties>
      <Property name="AlwaysOn">false</Property>
      <Property name="ManualPower">true</Property>
    </Properties>
    <Presentation>
      <Label>Телевизор</Label>
      <ControlGroup name="Misc">
        <Button><Label>Питание</Label><Position>3</Position><ActionId>100_PowerToggle_Hold</ActionId></Button>
        <Button><Label></Label><Icon>teletext_off</Icon><Position>4</Position><ActionId>100_Text_Press</ActionId></Button>
      </ControlGroup>
    </Presentation>
    <States>
      <State><Id>Power</Id><Value>Off</Value><Value>On</Value><Delay>8000</Delay>
        <DiscreteActions><SetAction><Action><Target>Device</Target>
          <Operation><Name>SendCommand</Name>
          <Parameter name="DeviceId">100</Parameter>
          <Parameter name="Command">PowerOff</Parameter>
          <Parameter name="Modifier">Press</Parameter></Operation></Action>
          <Name>Off</Name></SetAction>
        </DiscreteActions></State>
      <State><Id>Input</Id><Value>HDMI1</Value><Value>AV</Value></State>
    </States>
    <Numeric>
      <FixedDigits>0</FixedDigits>
      <FirstDigit><Digit value="1"><Action><Target>Device</Target>
        <Operation><Name>SendCommand</Name>
        <Parameter name="DeviceId">100</Parameter>
        <Parameter name="Command">1</Parameter>
        <Parameter name="Modifier">Press</Parameter></Operation></Action></Digit></FirstDigit>
    </Numeric>
    <Commands>
      <Properties><Property name="PressPreSilence">70</Property><Property name="HoldInterKey">100</Property></Properties>
      <Command><Name>PowerToggle</Name><Data><Protocol>2</Protocol><Code>0x0A</Code></Data></Command>
      <Command><Name>Text</Name><Data><Protocol>2</Protocol><Code>0x0B</Code></Data></Command>
    </Commands>
  </Device>
  <Activity>
    <Id>200</Id><Type>VirtualTelevisionN</Type>
    <Properties><Property name="PowerOffUnusedDevices">True</Property></Properties>
    <Presentation><Label>Смотреть ТВ</Label></Presentation>
    <Role><Name>DEFAULT</Name><DeviceId>100</DeviceId></Role>
    <Power><On>100</On><Off>300</Off></Power>
    <EnterActions>
      <Action><Target>Device</Target><Operation><Name>SetValue</Name>
        <Parameter name="DeviceId">100</Parameter><Parameter name="State">Input</Parameter>
        <Parameter name="Value">HDMI1</Parameter></Operation></Action>
      <Action><Target>Device</Target><Operation><Name>SendCommand</Name>
        <Parameter name="DeviceId">100</Parameter><Parameter name="Command">PowerToggle</Parameter>
        <Parameter name="Modifier">Press</Parameter></Operation></Action>
    </EnterActions>
  </Activity>
</Root>)";

} // namespace

TEST(UserConfiguration, ParsesDevice) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    ASSERT_EQ(config->devices.size(), 1U);
    const auto& device = config->devices.front();
    EXPECT_EQ(device.id, "100");
    EXPECT_EQ(device.type, "Television");
    EXPECT_EQ(device.manufacturer, "LG");
    EXPECT_EQ(device.model, "55UK");
    EXPECT_EQ(device.label, "Телевизор");
}

TEST(UserConfiguration, ParsesCommands) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& device = config->devices.front();
    ASSERT_EQ(device.commands.size(), 2U);
    EXPECT_EQ(device.commands[0].name, "PowerToggle");
    EXPECT_EQ(device.commands[0].protocol, 2);
    EXPECT_EQ(config->commandCount(), 2U);
}

TEST(UserConfiguration, ParsesButtons) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& device = config->devices.front();
    ASSERT_EQ(device.controlGroups.size(), 1U);
    const auto& group = device.controlGroups.front();
    EXPECT_EQ(group.name, "Misc");
    ASSERT_EQ(group.buttons.size(), 2U);

    EXPECT_EQ(group.buttons[0].label, "Питание");
    EXPECT_EQ(group.buttons[0].position, 3);
    EXPECT_EQ(group.buttons[0].actionId, "100_PowerToggle_Hold");
    EXPECT_TRUE(group.buttons[0].icon.empty());

    EXPECT_EQ(group.buttons[1].label, "");
    EXPECT_EQ(group.buttons[1].icon, "teletext_off");
    EXPECT_EQ(group.buttons[1].position, 4);
}

TEST(UserConfiguration, ParsesActivity) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    ASSERT_EQ(config->activities.size(), 1U);
    const auto& activity = config->activities.front();
    EXPECT_EQ(activity.id, "200");
    EXPECT_EQ(activity.type, "VirtualTelevisionN");
    EXPECT_EQ(activity.label, "Смотреть ТВ");
    ASSERT_EQ(activity.roles.size(), 1U);
    EXPECT_EQ(activity.roles[0].deviceId, "100");
    EXPECT_TRUE(activity.usesDevice("100"));
    EXPECT_FALSE(activity.usesDevice("1000"));
}

// Свойства устройства и его состояния — ровно то, что говорит файл: имена, значения
// по порядку файла, задержка в миллисекундах. Состояние без <Delay> — не ошибка:
// в настоящих файлах такие состояния есть.
TEST(UserConfiguration, ReadsDevicePropertiesAndStates) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& device = config->devices.front();
    EXPECT_EQ(device.properties, (std::vector<harmony::model::Property>{
        {"AlwaysOn", "false"}, {"ManualPower", "true"}}));

    ASSERT_EQ(device.states.size(), 2U);
    EXPECT_EQ(device.states[0].id, "Power");
    EXPECT_EQ(device.states[0].values, (std::vector<std::string>{"Off", "On"}));
    EXPECT_EQ(device.states[0].delayMs, 8000);
    EXPECT_EQ(device.states[1].id, "Input");
    EXPECT_EQ(device.states[1].values, (std::vector<std::string>{"HDMI1", "AV"}));
    EXPECT_FALSE(device.states[1].delayMs.has_value());

    // Прежние значения — из тех же состояний: их чтение не менялось.
    EXPECT_TRUE(device.powerControlled);
    EXPECT_EQ(device.inputs, (std::vector<std::string>{"HDMI1", "AV"}));
}

// Паузы — свойства блока <Commands>, а не устройства: по ним пульт считает время
// между одиночным нажатием и повторами удержания. Они читаются отдельно от
// свойств устройства и не смешиваются с ними.
TEST(UserConfiguration, ReadsPausePropertiesOfTheCommandsBlock) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& device = config->devices.front();
    EXPECT_EQ(device.timing, (std::vector<harmony::model::Property>{
        {"PressPreSilence", "70"}, {"HoldInterKey", "100"}}));
    EXPECT_EQ(device.properties, (std::vector<harmony::model::Property>{
        {"AlwaysOn", "false"}, {"ManualPower", "true"}}))
        << "свойства устройства остаются отдельными от пауз блока команд";
}

// Свойства активности: файл их хранит как имена и значения, модель их сохраняет.
// Действие перехода состояния — запись «каким шагом достигается значение»: Target,
// Operation и параметры в порядке файла. Цифры устройства — тот же шаг для каждой цифры.
TEST(UserConfiguration, ReadsStateActionsAndNumericKeys) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& device = config->devices.front();
    ASSERT_EQ(device.states.size(), 2U);
    ASSERT_EQ(device.states[0].groups.size(), 1U);
    EXPECT_EQ(device.states[0].groups[0].name, "DiscreteActions");
    ASSERT_EQ(device.states[0].groups[0].actions.size(), 1U);
    const auto& action = device.states[0].groups[0].actions[0];
    EXPECT_EQ(action.kind, "SetAction");
    EXPECT_EQ(action.value, "Off");
    ASSERT_EQ(action.steps.size(), 1U);
    EXPECT_EQ(action.steps[0].target, "Device");
    EXPECT_EQ(action.steps[0].operation, "SendCommand");
    EXPECT_EQ(action.steps[0].parameters, (std::vector<harmony::model::Property>{
        {"DeviceId", "100"}, {"Command", "PowerOff"}, {"Modifier", "Press"}}));
    EXPECT_TRUE(device.states[1].groups.empty()) << "состояние без действий — пустой список";

    ASSERT_TRUE(device.numeric.has_value());
    EXPECT_EQ(device.numeric->fixedDigits, 0);
    EXPECT_EQ(device.numeric->sections, (std::vector<std::string>{"FirstDigit"}));
    ASSERT_EQ(device.numeric->keys.size(), 1U);
    EXPECT_EQ(device.numeric->keys[0].first, "FirstDigit");
    EXPECT_EQ(device.numeric->keys[0].second.value, 1);
    EXPECT_EQ(device.numeric->keys[0].second.step.operation, "SendCommand");

    EXPECT_EQ(device.controllerId, 0);
}

TEST(UserConfiguration, ReadsActivityProperties) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& activity = config->activities.front();
    EXPECT_EQ(activity.properties,
              (std::vector<harmony::model::Property>{{"PowerOffUnusedDevices", "True"}}));
}

// P1: блоки файла, которые не принадлежат устройству или активности. Модель хранит их как
// данные: пользователь, контроллеры, хеш протоколов и факты «пустой элемент был».
TEST(UserConfiguration, ReadsDocumentBlocks) {
    const auto config = parseUserConfiguration(R"(<Root>
      <Properties><Property name="ProtocolCacheHash">0x8595F4FF</Property></Properties>
      <User><Id>9534329</Id><Properties><Property name="LocaleId">rus</Property></Properties>
        <Presentation><FirstName>Иван</FirstName><LastName>Петров</LastName></Presentation></User>
      <Controller><Id>0</Id><Type>Protocol Code</Type><Manufacturer>Logitech</Manufacturer>
        <Model>Harmony 1000-ish</Model><Properties/>
        <Presentation><Label>Harmony 1000-ish</Label></Presentation></Controller>
      <Device><Id>100</Id><Presentation><Label>ТВ</Label><ChannelList/></Presentation></Device>
      <Activity><Id>200</Id><Presentation><Label>ТВ</Label><ChannelList/></Presentation>
        <Role><Name>DEFAULT</Name><DeviceId>100</DeviceId><Presentation/></Role></Activity>
      <Protocols><Hash>0x8595F4FF</Hash></Protocols>
    </Root>)");
    ASSERT_TRUE(config) << config.error().message;

    EXPECT_EQ(config->user.id, "9534329");
    EXPECT_EQ(config->user.properties,
              (std::vector<harmony::model::Property>{{"LocaleId", "rus"}}));
    EXPECT_EQ(config->user.firstName, "Иван");
    EXPECT_EQ(config->user.lastName, "Петров");
    EXPECT_TRUE(config->user.presentation);

    ASSERT_EQ(config->controllers.size(), 1U);
    EXPECT_EQ(config->controllers[0].id, "0");
    EXPECT_EQ(config->controllers[0].type, "Protocol Code");
    EXPECT_EQ(config->controllers[0].manufacturer, "Logitech");
    EXPECT_EQ(config->controllers[0].model, "Harmony 1000-ish");
    EXPECT_EQ(config->controllers[0].label, "Harmony 1000-ish");

    ASSERT_TRUE(config->protocolsHash.has_value());
    EXPECT_EQ(*config->protocolsHash, "0x8595F4FF");
    EXPECT_TRUE(config->properties.empty())
        << "хеш хранится один раз — в поле protocolsHash, а не ещё и свойством";

    ASSERT_EQ(config->devices.size(), 1U);
    EXPECT_TRUE(config->devices[0].hasChannelList);
    ASSERT_EQ(config->activities.size(), 1U);
    EXPECT_TRUE(config->activities[0].hasChannelList);
    ASSERT_EQ(config->activities[0].roles.size(), 1U);
    EXPECT_TRUE(config->activities[0].roles[0].presentation);
}

// Чего в файле нет — того нет и в модели: флаги не выставляются, поля остаются пустыми.
TEST(UserConfiguration, MissingDocumentBlocksStayEmpty) {
    const auto config = parseUserConfiguration(
        R"(<Root><Device><Id>100</Id></Device><Activity><Id>200</Id></Activity></Root>)");
    ASSERT_TRUE(config) << config.error().message;

    EXPECT_TRUE(config->user.id.empty());
    EXPECT_TRUE(config->user.properties.empty());
    EXPECT_TRUE(config->user.firstName.empty());
    EXPECT_TRUE(config->user.lastName.empty());
    EXPECT_FALSE(config->user.presentation);
    EXPECT_TRUE(config->controllers.empty());
    EXPECT_FALSE(config->protocolsHash.has_value());
    EXPECT_FALSE(config->devices[0].hasChannelList);
    EXPECT_FALSE(config->activities[0].hasChannelList);
}

TEST(UserConfiguration, RejectsBadStateDelay) {
    const auto config = parseUserConfiguration(
        R"(<Root><Device><Id>1</Id><States><State><Id>Power</Id>
            <Delay>abc</Delay></State></States></Device></Root>)");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
    EXPECT_NE(config.error().message.find("abc"), std::string::npos) << config.error().message;
}

// Шаги запуска активности — тот же ActionStep: активность хранит не только входы, но и
// команды, которые отправляет при запуске. Вход остаётся чтением того же шага SetValue.
TEST(UserConfiguration, ReadsActivitySteps) {
    const auto config = parseUserConfiguration(kSmallConfig);
    ASSERT_TRUE(config) << config.error().message;

    const auto& activity = config->activities.front();
    ASSERT_EQ(activity.steps.size(), 2U);
    EXPECT_EQ(activity.steps[0].operation, "SetValue");
    EXPECT_EQ(activity.steps[1].operation, "SendCommand");
    EXPECT_EQ(activity.steps[1].parameters, (std::vector<harmony::model::Property>{
        {"DeviceId", "100"}, {"Command", "PowerToggle"}, {"Modifier", "Press"}}));
    EXPECT_EQ(activity.inputs,
              (std::vector<std::pair<std::string, std::string>>{{"100", "HDMI1"}}));
}

TEST(UserConfiguration, RejectsBrokenXml) {
    const auto config = parseUserConfiguration("<Root><Device>");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
}

TEST(UserConfiguration, RejectsWrongRoot) {
    const auto config = parseUserConfiguration("<Configuration><User><Id>0</Id></User></Configuration>");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
    EXPECT_EQ(config.error().message, "this is not UserConfiguration.xml: no <Root> element");
}

TEST(UserConfiguration, RejectsDeviceWithoutId) {
    const auto config = parseUserConfiguration(R"(<Root><Device><Type>Television</Type></Device></Root>)");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
}

TEST(UserConfiguration, RejectsBadButtonPosition) {
    const auto config = parseUserConfiguration(
        R"(<Root><Device><Id>1</Id><Presentation><ControlGroup name="Misc"><Button>
           <Label>X</Label><Position>abc</Position></Button></ControlGroup></Presentation></Device></Root>)");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
    EXPECT_NE(config.error().message.find("abc"), std::string::npos) << config.error().message;
}

TEST(UserConfiguration, RejectsNonNumericDeviceControllerId) {
    const auto config = parseUserConfiguration(
        R"(<Root><Device><Id>1</Id><ControllerId>z</ControllerId></Device></Root>)");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
    EXPECT_NE(config.error().message.find("z"), std::string::npos) << config.error().message;
}

// Числа в <Numeric> — те же правила, что у <Delay>: не число это ошибка разбора,
// а не молчаливый 0.
TEST(UserConfiguration, RejectsNonNumericDigitValue) {
    const auto config = parseUserConfiguration(
        R"(<Root><Device><Id>1</Id><Numeric><FixedDigits>0</FixedDigits>
           <FirstDigit><Digit value="x"><Action></Action></Digit></FirstDigit>
           </Numeric></Device></Root>)");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
    EXPECT_NE(config.error().message.find("x"), std::string::npos) << config.error().message;
}

TEST(UserConfiguration, RejectsNonNumericFixedDigits) {
    const auto config = parseUserConfiguration(
        R"(<Root><Device><Id>1</Id><Numeric><FixedDigits>y</FixedDigits>
           </Numeric></Device></Root>)");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::Format);
    EXPECT_NE(config.error().message.find("y"), std::string::npos) << config.error().message;
}

TEST(UserConfiguration, EmptyRootGivesEmptyConfig) {
    const auto config = parseUserConfiguration("<Root></Root>");
    ASSERT_TRUE(config) << config.error().message;
    EXPECT_TRUE(config->devices.empty());
    EXPECT_TRUE(config->activities.empty());
    EXPECT_TRUE(config->properties.empty());
}

TEST(UserConfiguration, MissingFileIsNotFound) {
    const auto config = readUserConfiguration("no-such-folder");
    ASSERT_FALSE(config);
    EXPECT_EQ(config.error().code, ErrorCode::NotFound);
}

// Файл и папка с файлом — тот же результат (решение: имя файла можно не указывать).
TEST(UserConfiguration, AcceptsFilePathAndFolderPath) {
    const harmony::test::TempFolder folder("userconfig");
    harmony::test::writeFile(folder.path() / "UserConfiguration.xml", kSmallConfig);

    const auto fromFolder = readUserConfiguration(folder.path());
    const auto fromFile = readUserConfiguration(folder.path() / "UserConfiguration.xml");
    ASSERT_TRUE(fromFolder) << fromFolder.error().message;
    ASSERT_TRUE(fromFile) << fromFile.error().message;
    EXPECT_EQ(fromFolder->devices.size(), fromFile->devices.size());
    EXPECT_EQ(fromFolder->devices.front().id, fromFile->devices.front().id);
}

// Регрессия на настоящих байтах: пульт читается, и каждая кнопка ссылается на известное
// устройство. Без `dumps/` тест пропускается — это проверка только на машине владельца.
TEST(UserConfiguration, RealDumpButtonsPointToKnownDevices) {
    const auto dump = harmony::test::dumpFile("EZHex/harmony900", "*.EZHex");
    if (dump.empty()) GTEST_SKIP() << "dumps/EZHex/harmony900 нет — только на машине владельца";

    const auto archive = harmony::test::archiveOf(dump);
    const std::string xml = harmony::test::entryText(archive, "userconfig/UserConfiguration.xml");
    if (xml.empty()) GTEST_SKIP() << "в дампе нет UserConfiguration.xml";

    const auto config = parseUserConfiguration(xml);
    ASSERT_TRUE(config) << config.error().message;

    for (const auto& device : config->devices) {
        for (const auto& group : device.controlGroups) {
            for (const auto& button : group.buttons) {
                const std::string deviceId = button.actionId.substr(0, button.actionId.find('_'));
                EXPECT_NE(config->findDevice(deviceId), nullptr) << button.actionId;
            }
        }
    }
}
