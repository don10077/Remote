/**
 * @file configTrimTest.cpp
 * @brief Команды сверх предела целевой модели не попадают в пакет для пульта.
 *
 * Предел 87 команд на устройство — замер 06.12 на 1100 (support/remote-limits.md),
 * в каталоге — `maxCommandsPerDevice`. Тесты строят конфигурацию в коде (правило 19):
 * ресивер с командами Cmd0…CmdN−1 (Device Sequence, как у 1100), кнопки на трёх
 * последних, активность шлёт последнюю. Документ открывается из .EZHex с идентичностью
 * 1100 (skin 62): без пакета документ считает себя 900, и проверка идентичности
 * записи на 1100 не пропускает.
 */

#include "configFixtures.h"

#include "harmony/core/configDocument.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/projectJson.h"
#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/formats/zipArchive.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

using namespace harmony;

namespace {

constexpr const char* kReceiver = harmony::test::kReceiverId; ///< Ресивер — сверх предела
constexpr const char* kActivity = harmony::test::kActivityId; ///< Активность со ссылкой на хвост

using Image = std::vector<std::uint8_t>;

void put(Image& image, std::size_t at, std::uint32_t value, int bytes) {
    if (image.size() < at + static_cast<std::size_t>(bytes)) {
        image.resize(at + static_cast<std::size_t>(bytes), 0);
    }
    for (int i = 0; i < bytes; ++i) {
        image[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

// Раскладка SsIr.bin фикстуры (упрощённый deviceSequenceTest): сигнал нажатия,
// несущая 38 кГц, запись, таблица одного устройства и корень.
constexpr std::size_t kPress = 0x10;
constexpr std::size_t kCarrier38 = 0x70;
constexpr std::size_t kRecord = 0x90;
constexpr std::size_t kDevice0 = 0xE0;
constexpr std::size_t kRoot = 0x300;

/// SsIr.bin 1100: одно устройство с @p count последовательностями; все указывают
/// на одну и ту же запись нажатия — проверка пакета смотрит на наличие сигнала.
Image sequenceFile(int count) {
    Image file(kRoot + 8, 0);
    put(file, 0, 1, 2);
    put(file, 2, kRoot, 3);

    const std::uint16_t press[] = {0x7FFF, 0x1B58, 0x8000 | 9000, 4500, 0x8000 | 560, 0x0001, 0x0000};
    for (std::size_t i = 0; i < std::size(press); ++i) put(file, kPress + 2 * i, press[i], 2);

    put(file, kCarrier38, 0, 1);
    put(file, kCarrier38 + 1, 26316, 3); // 38 кГц
    put(file, kCarrier38 + 4, 13158, 3);

    put(file, kRecord, 1, 1);
    put(file, kRecord + 1, kCarrier38, 3);
    put(file, kRecord + 4, 1, 1);
    put(file, kRecord + 5, kPress, 3);
    put(file, kRecord + 8, 0, 3);

    put(file, kDevice0, 0, 1);
    put(file, kDevice0 + 1, static_cast<std::uint32_t>(count), 2);
    for (int i = 0; i < count; ++i) {
        put(file, kDevice0 + 3 + 3 * static_cast<std::size_t>(i), kRecord, 3);
    }

    put(file, kRoot, 1, 1);
    put(file, kRoot + 1, kDevice0, 3);
    return file;
}

/// UserConfiguration.xml 1100: ресивер с @p count командами Device Sequence Cmd0…CmdN−1,
/// кнопка на каждой из трёх последних; активность 300 шлёт последнюю команду.
std::string limitFixtureXml(int count) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Root><Properties><Property name=\"version\">1.0</Property></Properties>"
        "<Controller><Id>0</Id><Type>Device Sequence</Type>"
        "<Presentation><Label>1100</Label></Presentation></Controller>"
        "<Device><Id>100</Id><Type>Television</Type><Manufacturer>LG</Manufacturer>"
        "<Model>55UK</Model><Presentation><Label>Телевизор</Label></Presentation>"
        "<Commands/></Device>"
        "<Device><Id>200</Id><Type>Receiver</Type><Manufacturer>Denon</Manufacturer>"
        "<Model>AVR-X4000</Model><Presentation><Label>Ресивер</Label>"
        "<ControlGroup name=\"Misc\">";
    for (int i = count - 3; i < count; ++i) {
        xml += "<Button><Label>Btn" + std::to_string(i) + "</Label><Position>" + std::to_string(i) +
               "</Position><ActionId>200_Cmd" + std::to_string(i) +
               "_Press</ActionId></Button>";
    }
    xml += "</ControlGroup></Presentation><Commands>";
    for (int i = 0; i < count; ++i) {
        xml += "<Command><Name>Cmd" + std::to_string(i) + "</Name><Data><ControllerId>0</ControllerId>"
               "<Press><DeviceIndex>0</DeviceIndex><SequenceIndex>" + std::to_string(i) +
               "</SequenceIndex></Press></Data></Command>";
    }
    const std::string last = "Cmd" + std::to_string(count - 1);
    xml += "</Commands></Device>"
           "<Activity><Id>300</Id><Type>VirtualTelevisionN</Type>"
           "<Presentation><Label>Смотреть ТВ</Label>"
           "<ControlGroup name=\"Misc\"><Button><Label>Хвост</Label><Position>1</Position>"
           "<ActionId>200_" + last + "_Press</ActionId></Button></ControlGroup></Presentation>"
           "<EnterActions><Action><Target>Device</Target><Operation><Name>SendCommand</Name>"
           "<Parameter name=\"DeviceId\">200</Parameter>"
           "<Parameter name=\"Command\">" + last + "</Parameter></Operation></Action></EnterActions>"
           "</Activity></Root>";
    return xml;
}

/// .EZHex 1100: архив с конфигурацией и SsIr.bin, идентичность skin 62.
Result<ConfigDocument> document1100(int commands) {
    constexpr std::uint32_t kTime = 1'700'000'000;
    formats::ZipArchive archive;
    archive.entries.push_back(formats::makeEntry("userconfig/", 040775, {}, kTime));
    const std::string xml = limitFixtureXml(commands);
    formats::Bytes content(xml.begin(), xml.end());
    archive.entries.push_back(
        formats::makeEntry("userconfig/UserConfiguration.xml", 0100775, content, kTime));
    const Image ssIr = sequenceFile(commands);
    formats::Bytes sequences(ssIr.begin(), ssIr.end());
    archive.entries.push_back(
        formats::makeEntry("userconfig/SsIr.bin", 0100775, sequences, kTime));

    formats::EzHex file;
    file.identity = {11, 62};
    file.payload = formats::writeZip(archive);
    auto bytes = formats::writeEzHex(file);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    auto document = ConfigDocument::fromEzHex(*bytes, "limit");
    if (!document) {
        return std::unexpected(std::move(document.error()));
    }
    if (auto chosen = document->setTargetRemote("1100"); !chosen) {
        return std::unexpected(std::move(chosen.error()));
    }
    return std::move(*document);
}

} // namespace

// Команды сверх предела в пакет не кладутся, ссылки на них убираются, исходный
// документ не меняется.
TEST(CommandLimitTrim, RemoteGetsOnlyTheFirstLimitCommands) {
    auto document = document1100(88);
    ASSERT_TRUE(document) << (document ? "" : document.error().message);

    auto bytes = document->toEzHex(true, "1100");
    ASSERT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    auto remote = ConfigDocument::fromEzHex(*bytes, "remote");
    ASSERT_TRUE(remote) << (remote ? "" : remote.error().message);

    const model::Device* receiver = remote->model().findDevice(kReceiver);
    ASSERT_NE(receiver, nullptr);
    EXPECT_EQ(receiver->commands.size(), 87U) << "предел 87: команда Cmd87 — первая мёртвая";
    EXPECT_NE(receiver->findCommand("Cmd86"), nullptr);
    EXPECT_EQ(receiver->findCommand("Cmd87"), nullptr);

    // Кнопки: живые остались, кнопка мёртвой команды ушла.
    int buttons = 0;
    bool deadButton = false;
    for (const auto& group : receiver->controlGroups) {
        for (const auto& button : group.buttons) {
            ++buttons;
            deadButton = deadButton || button.actionId.find("Cmd87") != std::string::npos;
        }
    }
    EXPECT_FALSE(deadButton) << "кнопка мёртвой команды не должна дожить до пульта";
    EXPECT_EQ(buttons, 2);

    // Активность: шаг и кнопка мёртвой команды убраны.
    const model::Activity* activity = remote->model().findActivity(kActivity);
    ASSERT_NE(activity, nullptr);
    for (const auto& step : activity->steps) {
        EXPECT_NE(step.operation, "SendCommand") << "шаг мёртвой команды остался в активности";
    }
    bool deadActivityButton = false;
    for (const auto& group : activity->controlGroups) {
        for (const auto& button : group.buttons) {
            deadActivityButton = deadActivityButton ||
                                 button.actionId.find("Cmd87") != std::string::npos;
        }
    }
    EXPECT_FALSE(deadActivityButton);

    // Проверка пакета: кнопок с несуществующими командами нет.
    for (const auto& problem : remote->check()) {
        EXPECT_EQ(problem.what.format.find("no such command"), std::string::npos)
            << problem.what.format;
    }

    // Исходный документ не меняется: все 88 команд на месте.
    const model::Device* source = document->model().findDevice(kReceiver);
    ASSERT_NE(source, nullptr);
    EXPECT_EQ(source->commands.size(), 88U);
}

// Ровно предел — пакет без исключений; модель без предела (900) получает все команды.
TEST(CommandLimitTrim, AtTheLimitAndWithoutALimitNothingIsTrimmed) {
    auto atLimit = document1100(87);
    ASSERT_TRUE(atLimit) << (atLimit ? "" : atLimit.error().message);
    auto bytes = atLimit->toEzHex(true, "1100");
    ASSERT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    auto remote = ConfigDocument::fromEzHex(*bytes, "remote");
    ASSERT_TRUE(remote) << (remote ? "" : remote.error().message);
    EXPECT_EQ(remote->model().findDevice(kReceiver)->commands.size(), 87U);

    // 900: формат 900 (Протокол/Код), идентичность 61 — предела команд нет.
    std::string wide =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Root><Properties><Property name=\"version\">1.0</Property>"
        "<Property name=\"HarmonyTargetRemote\">900</Property></Properties>"
        "<Device><Id>200</Id><Type>Receiver</Type><Manufacturer>Denon</Manufacturer>"
        "<Model>AVR-X4000</Model><Presentation><Label>Ресивер</Label></Presentation>"
        "<Commands>";
    for (int i = 0; i < 200; ++i) {
        wide += "<Command><Name>Cmd" + std::to_string(i) + "</Name><Data><Protocol>0</Protocol>"
                "<Code>0x00000000010001000300</Code></Data></Command>";
    }
    wide += "</Commands></Device></Root>";
    auto noLimit = harmony::test::openFixture(wide);
    auto full = noLimit.toEzHex(true, "900");
    ASSERT_TRUE(full) << (full ? "" : full.error().message);
    auto reopened = ConfigDocument::fromEzHex(*full, "remote");
    ASSERT_TRUE(reopened) << (reopened ? "" : reopened.error().message);
    EXPECT_EQ(reopened->model().findDevice(kReceiver)->commands.size(), 200U)
        << "900 без предела команд: пакет получает все команды";
}

// trimCommandsFor() правит документ, на котором вызван, и повторяем.
TEST(CommandLimitTrim, TrimMethodEditsTheDocumentItIsCalledOn) {
    auto document = document1100(88);
    ASSERT_TRUE(document) << (document ? "" : document.error().message);

    // 900 — предела нет: ничего не исключается.
    ASSERT_TRUE(document->trimCommandsFor("900"));
    EXPECT_EQ(document->model().findDevice(kReceiver)->commands.size(), 88U);

    // 1100 — хвост и ссылки убраны.
    ASSERT_TRUE(document->trimCommandsFor("1100"));
    const model::Device* receiver = document->model().findDevice(kReceiver);
    ASSERT_NE(receiver, nullptr);
    EXPECT_EQ(receiver->commands.size(), 87U);
    EXPECT_EQ(receiver->findCommand("Cmd87"), nullptr);

    // Повторное применение ничего не находит и не ломает.
    ASSERT_TRUE(document->trimCommandsFor("1100"));
    EXPECT_EQ(document->model().findDevice(kReceiver)->commands.size(), 87U);
}

// Выключение для одной модели не трогает пакет другой: флаг reversable, команды на месте.
TEST(CommandDisabled, DisablingForOneModelDoesNotAffectTheOther) {
    auto document = document1100(88);
    ASSERT_TRUE(document) << (document ? "" : document.error().message);

    // Cmd0 выключена для 900 — для пульта 1100 она остаётся.
    ASSERT_TRUE(document->setCommandDisabled(kReceiver, "Cmd0", "900", true));
    const model::Device* source = document->model().findDevice(kReceiver);
    ASSERT_NE(source, nullptr);
    ASSERT_NE(source->findCommand("Cmd0"), nullptr);
    ASSERT_EQ(source->findCommand("Cmd0")->disabledFor.size(), 1U);
    EXPECT_EQ(source->findCommand("Cmd0")->disabledFor[0], "900");

    auto bytes = document->toEzHex(true, "1100");
    ASSERT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    auto remote = ConfigDocument::fromEzHex(*bytes, "remote");
    ASSERT_TRUE(remote) << (remote ? "" : remote.error().message);
    EXPECT_EQ(remote->model().findDevice(kReceiver)->commands.size(), 87U)
        << "выключено для 900: для 1100 пакет режет только предел";
    EXPECT_NE(remote->model().findDevice(kReceiver)->findCommand("Cmd0"), nullptr);

    // Включили обратно — флаг снят.
    ASSERT_TRUE(document->setCommandDisabled(kReceiver, "Cmd0", "900", false));
    EXPECT_TRUE(document->model().findDevice(kReceiver)->findCommand("Cmd0")->disabledFor.empty());
}

// Команда, выключенная для целевой модели, уходит из пакета со ссылками, и проверка
// сообщает, сколько команд выключено.
TEST(CommandDisabled, DisabledForTargetGoneWithButtonsAndWarning) {
    auto document = document1100(88);
    ASSERT_TRUE(document) << (document ? "" : document.error().message);

    // Cmd85 выключена для 1100: на ней есть кнопка (кнопки на трёх последних).
    ASSERT_TRUE(document->setCommandDisabled(kReceiver, "Cmd85", "1100", true));

    auto bytes = document->toEzHex(true, "1100");
    ASSERT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    auto remote = ConfigDocument::fromEzHex(*bytes, "remote");
    ASSERT_TRUE(remote) << (remote ? "" : remote.error().message);

    const model::Device* receiver = remote->model().findDevice(kReceiver);
    ASSERT_NE(receiver, nullptr);
    EXPECT_EQ(receiver->commands.size(), 86U) << "87 по пределу минус выключенная Cmd85";
    EXPECT_EQ(receiver->findCommand("Cmd85"), nullptr);
    for (const auto& group : receiver->controlGroups) {
        for (const auto& button : group.buttons) {
            EXPECT_EQ(button.actionId.find("Cmd85"), std::string::npos)
                << "кнопка выключенной команды осталась в пакете";
        }
    }

    // Проверка предупреждает: N команд выключено для этого пульта.
    bool warned = false;
    for (const auto& problem : document->check()) {
        if (problem.severity == Problem::Severity::Warning &&
            problem.what.format.find("disabled for this remote") != std::string::npos) {
            warned = true;
        }
    }
    EXPECT_TRUE(warned) << "проверка должна сообщать о выключенных командах";

    // Исходный документ не меняется: команда на месте, флаг — reversible.
    const model::Device* source = document->model().findDevice(kReceiver);
    ASSERT_NE(source, nullptr);
    ASSERT_NE(source->findCommand("Cmd85"), nullptr);
    EXPECT_EQ(source->commands.size(), 88U);
}

// Открывший документ 900 читает <DisabledFor> и хранит список моделей.
TEST(CommandDisabled, XmlRoundTripKeepsDisabledModels) {
    std::string xml =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<Root><Properties><Property name=\"version\">1.0</Property></Properties>"
        "<Device><Id>200</Id><Type>Receiver</Type><Manufacturer>Denon</Manufacturer>"
        "<Model>AVR-X4000</Model><Presentation><Label>Ресивер</Label></Presentation>"
        "<Commands>"
        "<Command><Name>Off</Name><Data><Protocol>0</Protocol>"
        "<Code>0x00000000010001000300</Code></Data>"
        "<DisabledFor>900, 1000i</DisabledFor></Command>"
        "</Commands></Device></Root>";
    const ConfigDocument document = harmony::test::openFixture(xml);
    const model::Device* receiver = document.model().findDevice(kReceiver);
    ASSERT_NE(receiver, nullptr);
    const model::Command* off = receiver->findCommand("Off");
    ASSERT_NE(off, nullptr);
    ASSERT_EQ(off->disabledFor.size(), 2U);
    EXPECT_EQ(off->disabledFor[0], "900");
    EXPECT_EQ(off->disabledFor[1], "1000i");

    // Запись обратно: <DisabledFor> читается тем же читателем.
    const std::string written = document.toXml();
    auto again = formats::parseUserConfiguration(written);
    ASSERT_TRUE(again) << (again ? "" : again.error().message);
    const model::Command* back = again->findDevice(kReceiver)->findCommand("Off");
    ASSERT_NE(back, nullptr);
    EXPECT_EQ(back->disabledFor, (std::vector<std::string>{"900", "1000i"}));
}

// Проект JSON хранит выключенные модели: перенос между проектами их не теряет.
TEST(CommandDisabled, ProjectJsonKeepsDisabledModels) {
    auto document = document1100(88);
    ASSERT_TRUE(document) << (document ? "" : document.error().message);
    ASSERT_TRUE(document->setCommandDisabled(kReceiver, "Cmd0", "900", true));

    const std::string json = formats::writeProjectConfig(document->model());
    auto back = formats::parseProjectConfig(json);
    ASSERT_TRUE(back) << (back ? "" : back.error().message);
    const model::Command* off = back->findDevice(kReceiver)->findCommand("Cmd0");
    ASSERT_NE(off, nullptr);
    EXPECT_EQ(off->disabledFor, (std::vector<std::string>{"900"}));
}
