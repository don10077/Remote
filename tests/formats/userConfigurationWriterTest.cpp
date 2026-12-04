/**
 * @file userConfigurationWriterTest.cpp
 * @brief P1: писатель модели в UserConfiguration.xml — пишет то, что модель хранит, и ничего
 *        не придумывает.
 *
 * Тест был красным как «функции нет»: `harmony::formats::writeUserConfiguration` не существовала,
 * файл не собирался. Ожидания следуют из конструкции фикстуры (правило 19) и из формы, измеренной
 * по настоящим файлам (инвентаризация P0): писатель пишет только данные модели.
 */

#include "formatFixtures.h"
#include "dumpFiles.h"

#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/model/remoteConfig.h"

#include <gtest/gtest.h>
#include <pugixml.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using harmony::formats::parseUserConfiguration;
using harmony::formats::writeUserConfiguration;

namespace {

harmony::model::ActionStep step(std::string target, std::string operation,
                                std::vector<harmony::model::Property> parameters) {
    harmony::model::ActionStep item;
    item.target = std::move(target);
    item.operation = std::move(operation);
    item.parameters = std::move(parameters);
    return item;
}

/// Модель, собранная как файл: свойства устройства, состояния с действиями, цифры, активности.
harmony::model::RemoteConfig model() {
    harmony::model::RemoteConfig config;
    config.properties = {{"version", "1.0"}};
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

    harmony::model::DeviceState input;
    input.id = "Input";
    input.values = {"HDMI1", "AV"};
    device.states = {power, input};
    device.inputs = input.values;
    device.powerControlled = true;

    harmony::model::NumericKeyboard numeric;
    numeric.fixedDigits = 0;
    numeric.sections = {"FirstDigit", "MiddleDigit"};
    harmony::model::NumericKey one;
    one.value = 1;
    one.step = step("Device", "SendCommand", {{"DeviceId", "100"}, {"Command", "Number1"}});
    numeric.keys.push_back({"FirstDigit", one});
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
    device.commands.push_back(sequence);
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

/// Текст без пробелов по краям: форматирование файла в сравнение не входит.
std::string_view trimmed(std::string_view text) {
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())) != 0) {
        text.remove_prefix(1);
    }
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())) != 0) {
        text.remove_suffix(1);
    }
    return text;
}

/**
 * @brief Форма семейства: у физической клавиши (`Button` с атрибутом `name`) нет `<Position>0</Position>`.
 *
 * Так в настоящих файлах 900/1100 (P0): из 793 кнопок `<Position>` есть только у 319 экранных.
 * Писатель держит ту же форму (X4), поэтому нулевая позиция физической клавиши в сравнение не
 * входит — модель её от «элемента не было» не отличает, и настоящим файлам она не нужна.
 */
bool isFamilyFormPosition(const pugi::xml_node& parent, const pugi::xml_node& child) {
    if (std::string_view(parent.name()) != "Button" || !parent.attribute("name")) {
        return false;
    }
    return std::string_view(child.name()) == "Position" && std::string_view(child.text().get()) == "0";
}

/**
 * @brief Канонический вид дерева для сравнения «по смыслу».
 *
 * Порядок дочерних элементов не важен (решение владельца 03.12.2026): разборщику он не нужен,
 * у 900 `Presentation` идёт до `Properties`, у 1100 — наоборот. Порядок атрибутов тоже не важен.
 * Комментарии и XML-декларация не сравниваются: маркера `not-sent` в настоящих файлах нет (P0).
 */
std::string treeForm(const pugi::xml_node& element) {
    std::vector<std::pair<std::string, std::string>> attributes;
    for (const pugi::xml_attribute attribute : element.attributes()) {
        attributes.emplace_back(attribute.name(), attribute.value());
    }
    std::sort(attributes.begin(), attributes.end());

    std::string text;
    std::vector<std::string> children;
    for (const pugi::xml_node child : element.children()) {
        if (child.type() == pugi::node_element) {
            if (!isFamilyFormPosition(element, child)) {
                children.push_back(treeForm(child));
            }
        } else if (child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata) {
            text.append(trimmed(child.value()));
        }
    }
    std::sort(children.begin(), children.end());

    std::string form = element.name();
    for (const auto& [name, value] : attributes) {
        form += ' ';
        form += name;
        form += '=';
        form += value;
    }
    form += " |";
    form += text;
    form += "|\n";
    for (const auto& child : children) {
        form += child;
    }
    return form;
}

/// Запись из модели повторяет исходный XML по смыслу: без учёта порядка элементов и пробелов.
void expectSameTree(const std::string& original, const std::string& written) {
    pugi::xml_document expected;
    pugi::xml_document actual;
    ASSERT_TRUE(expected.load_string(original.c_str())) << original.substr(0, 200);
    ASSERT_TRUE(actual.load_string(written.c_str())) << written.substr(0, 200);
    ASSERT_TRUE(expected.document_element());
    ASSERT_TRUE(actual.document_element());
    EXPECT_EQ(treeForm(expected.document_element()), treeForm(actual.document_element()))
        << written.substr(0, 1000);
}

const std::filesystem::path kFixtures = std::filesystem::path(HARMONY_TEST_DATA_DIR) / "fixtures";

} // namespace

// Писатель пишет каждое поле модели: раньше свойства устройства, состояния, цифры,
// `<ControllerId>`, `CodeSource` и шаги активности в файл не попадали.
TEST(UserConfigurationWriter, WritesEveryFieldTheModelStores) {
    const harmony::model::RemoteConfig source = model();
    const auto parsed = parseUserConfiguration(writeUserConfiguration(source));
    ASSERT_TRUE(parsed) << parsed.error().message;
    EXPECT_EQ(*parsed, source) << writeUserConfiguration(source);
}

// Блоки документа: пользователь, контроллер, хеш протоколов и пустые элементы. Хеш в файле
// живёт дважды — свойством ProtocolCacheHash и <Protocols><Hash>; модель хранит его один раз.
TEST(UserConfigurationWriter, WritesDocumentBlocks) {
    const std::string xml = writeUserConfiguration(model());
    EXPECT_NE(xml.find("<User><Id>9534329</Id><Properties><Property name=\"LocaleId\">rus</Property>"
                       "</Properties><Presentation><FirstName>Иван</FirstName>"
                       "<LastName>Петров</LastName></Presentation></User>"),
              std::string::npos) << xml;
    EXPECT_NE(xml.find("<Controller><Id>0</Id><Type>Protocol Code</Type>"
                       "<Manufacturer>Logitech</Manufacturer><Model>Harmony 1000-ish</Model>"
                       "<Properties><Property name=\"X\">Y</Property></Properties>"
                       "<Presentation><Label>Harmony 1000-ish</Label></Presentation></Controller>"),
              std::string::npos) << xml;
    EXPECT_NE(xml.find("<Property name=\"ProtocolCacheHash\">0x8595F4FF</Property>"),
              std::string::npos) << xml;
    EXPECT_NE(xml.find("<Protocols><Hash>0x8595F4FF</Hash></Protocols>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<ChannelList/>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<Role><Name>DEFAULT</Name><DeviceId>100</DeviceId><Presentation/></Role>"),
              std::string::npos) << xml;
}

// Модель без данных — писатель ничего не добавляет: не придумывает свойство `version`,
// не пишет пустые блоки, не пишет `Transport` (значение `Ir` — отсутствие текста в файле),
// не пишет `<Delay>`, `<Numeric>`, `CodeSource`, `<Role>` и `<Power>`.
TEST(UserConfigurationWriter, DoesNotInventValues) {
    harmony::model::RemoteConfig source;
    harmony::model::Device device;
    device.id = "100";
    harmony::model::Command command;
    command.name = "PowerToggle";
    device.commands.push_back(command);
    harmony::model::Activity activity;
    activity.id = "200";
    source.devices.push_back(device);
    source.activities.push_back(activity);

    const std::string xml = writeUserConfiguration(source);
    for (const char* invented : {"<Properties>", "<States>", "<Numeric>", "<Delay>",
                                 "<Transport>", "<CodeSource>", "<Role>", "<Power>",
                                 "<Press>", "<Hold>", "<User>", "<Controller>", "<Protocols>",
                                 "<ChannelList", "name=\"\""}) {
        EXPECT_EQ(xml.find(invented), std::string::npos) << invented << "\n" << xml;
    }

    const auto parsed = parseUserConfiguration(xml);
    ASSERT_TRUE(parsed) << parsed.error().message;
    EXPECT_EQ(*parsed, source) << xml;
}

// Форма кнопки — как её пишет семейство (измерено по настоящим файлам): физическая клавиша —
// имя без позиции; экранная кнопка — без атрибута `name`, значок пишется только когда он есть.
TEST(UserConfigurationWriter, KeepsTheFamilyFormOfButtons) {
    const std::string xml = writeUserConfiguration(model());
    EXPECT_NE(xml.find("<ControlGroup name=\"Misc\">"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<Button name=\"Power\"><Label>Питание</Label>"
                       "<ActionId>100_PowerToggle_Hold</ActionId></Button>"), std::string::npos) << xml;
    EXPECT_NE(xml.find("<Button><Label>DVR</Label><Icon>teletext_off</Icon><Position>4</Position>"
                       "<ActionId>100_Text_Press</ActionId></Button>"), std::string::npos) << xml;
}

// Порядок элементов устройства и активности — тот, что зафиксирован шагом X4: писатель держит
// один порядок для всех семейств, разборщику порядок дочерних элементов не важен.
TEST(UserConfigurationWriter, KeepsTheOrderOfElements) {
    const std::string xml = writeUserConfiguration(model());
    const auto properties = xml.find("<Properties><Property name=\"AlwaysOn\">false</Property>");
    const auto presentation = xml.find("<Presentation><Label>Телевизор</Label>");
    const auto states = xml.find("<State><Id>Power</Id>");
    const auto numeric = xml.find("<Numeric>");
    const auto commands = xml.find("<Commands>");
    const auto command = xml.find("<Command><Name>PowerToggle</Name>");
    ASSERT_NE(properties, std::string::npos) << xml;
    ASSERT_NE(presentation, std::string::npos) << xml;
    ASSERT_NE(states, std::string::npos) << xml;
    ASSERT_NE(numeric, std::string::npos) << xml;
    ASSERT_NE(commands, std::string::npos) << xml;
    ASSERT_NE(command, std::string::npos) << xml;
    EXPECT_LT(properties, presentation) << "свойства устройства — до <Presentation>";
    EXPECT_LT(presentation, states) << "<States> — после <Presentation>";
    EXPECT_LT(states, numeric) << "<Numeric> — после <States>";
    EXPECT_LT(numeric, commands) << "<Commands> — после <Numeric>";
    EXPECT_LT(commands, command) << "паузы команд — свойства блока <Commands>";

    const auto activityProperties = xml.find("<Activity><Id>200</Id><Type>VirtualTelevisionN</Type>"
                                             "<Properties>");
    const auto enter = xml.find("<EnterActions>");
    ASSERT_NE(activityProperties, std::string::npos) << xml;
    ASSERT_NE(enter, std::string::npos) << xml;
    EXPECT_LT(enter, xml.find("<Role>")) << "<Role> — после <EnterActions>";
    EXPECT_LT(xml.find("<Role>"), xml.find("<Power>")) << "<Power> — после <Role>";
}

/// Круг: файл → модель → файл → модель. Модель должна остаться той же.
void roundTrip(const std::string& xml) {
    const auto first = parseUserConfiguration(xml);
    ASSERT_TRUE(first) << first.error().message;
    const auto again = parseUserConfiguration(writeUserConfiguration(*first));
    ASSERT_TRUE(again) << again.error().message << "\n" << writeUserConfiguration(*first);
    EXPECT_EQ(*again, *first);
}

// Фикстуры в git — маленькие: проверяют базовую форму (свойства, кнопки, активность) и
// что запись повторяет дерево.
TEST(UserConfigurationWriter, RoundTripKeepsFixtures) {
    for (const char* name : {"xml-unknown-target.xml", "xml-no-target.xml", "xml-empty-page.xml"}) {
        const std::string xml = harmony::test::readText(kFixtures / name);
        roundTrip(xml);
        const auto parsed = parseUserConfiguration(xml);
        ASSERT_TRUE(parsed) << name << ": " << parsed.error().message;
        expectSameTree(xml, writeUserConfiguration(*parsed));
    }
}

// Приёмка P1 на настоящем файле 900 (без папки `backup/` тест пропускается): дерево записи
// совпадает с исходным без учёта порядка. Пять блоков P0 — `<User>`, `<Controller>`,
// `<Protocols>`, пустые `<ChannelList/>` и `<Role><Presentation/>` — в модели, поэтому
// расхождений нет. Второй снимок (1100), если он появится в `backup/`, проверяется так же.
TEST(UserConfigurationWriter, RealBackupKeepsTheWholeTree) {
    const std::filesystem::path folder = std::filesystem::path(HARMONY_SOURCE_DIR) / "backup";
    std::error_code error;
    if (!std::filesystem::exists(folder, error)) {
        GTEST_SKIP() << "нет папки backup/";
    }
    std::size_t checked = 0;
    for (const auto& entry : std::filesystem::recursive_directory_iterator(folder)) {
        if (!entry.is_regular_file() || entry.path().filename() != "UserConfiguration.xml") {
            continue;
        }
        const std::string xml = harmony::test::readText(entry.path());
        const auto parsed = parseUserConfiguration(xml);
        ASSERT_TRUE(parsed) << entry.path().string() << ": " << parsed.error().message;
        expectSameTree(xml, writeUserConfiguration(*parsed));
        ++checked;
    }
    if (checked == 0) {
        GTEST_SKIP() << "в backup/ нет UserConfiguration.xml";
    }
}

// Настоящие файлы пульта (без `dumps/` тест пропускается): в них есть `User`, `Controller`,
// `Protocols`, пустые `ChannelList` и `Role/Presentation` — модель хранит их с P1, поэтому
// круг проверяет весь файл, а не только устройства и активности.
TEST(UserConfigurationWriter, RoundTripKeepsRealFiles) {
    const auto files = harmony::test::dumpFiles("EZHex", "*.EZHex");
    if (files.empty()) {
        GTEST_SKIP() << "нет папки dumps/";
    }
    std::size_t checked = 0;
    for (const auto& path : files) {
        const auto archive = harmony::test::archiveOf(path);
        const std::string xml = harmony::test::entryText(archive, "userconfig/UserConfiguration.xml");
        if (xml.empty()) continue;
        roundTrip(xml);
        ++checked;
    }
    if (checked == 0) {
        GTEST_SKIP() << "в dumps/ нет файлов с userconfig/UserConfiguration.xml";
    }
}

// Модель, собранная программой (не из файла): входы устройства — поле модели, отдельного
// элемента в файле нет. Писатель сохраняет прежний путь: состояние `Input` из поля `inputs`,
// поэтому круг не теряет входы.
TEST(UserConfigurationWriter, KeepsInputsOfAModelBuiltByTheProgram) {
    harmony::model::RemoteConfig source;
    harmony::model::Device device;
    device.id = "100";
    device.inputs = {"HDMI1"};
    source.devices.push_back(device);

    const std::string xml = writeUserConfiguration(source);
    EXPECT_NE(xml.find("<States><State><Id>Input</Id><Value>HDMI1</Value></State></States>"),
              std::string::npos) << xml;

    const auto parsed = parseUserConfiguration(xml);
    ASSERT_TRUE(parsed) << parsed.error().message;
    EXPECT_EQ(parsed->devices.front().inputs, device.inputs) << xml;
}

// P3: пометка «не отправлять на пульт» — часть модели, значит писатель обязан её сохранять.
// Иначе документ, собранный из модели, терял бы её при каждом сохранении.
TEST(UserConfigurationWriter, KeepsTheNotSentMarkers) {
    harmony::model::RemoteConfig source;
    harmony::model::Device device;
    device.id = "100";
    device.notSent = true;
    source.devices.push_back(device);
    harmony::model::Activity activity;
    activity.id = "200";
    activity.notSent = true;
    source.activities.push_back(activity);

    const std::string xml = writeUserConfiguration(source);
    EXPECT_NE(xml.find("<!--harmony:not-sent-->"), std::string::npos) << xml;

    const auto parsed = parseUserConfiguration(xml);
    ASSERT_TRUE(parsed) << parsed.error().message;
    ASSERT_EQ(parsed->devices.size(), 1U);
    EXPECT_TRUE(parsed->devices.front().notSent) << xml;
    ASSERT_EQ(parsed->activities.size(), 1U);
    EXPECT_TRUE(parsed->activities.front().notSent) << xml;
}
