/**
 * @file deviceSequenceTest.cpp
 * @brief D1 и D2 для команд Device Sequence пульта 1100: ссылки Press/Hold, сигналы,
 *        запрет правок и экспорт пакета без потери исходных данных. Набор файлов сохраняет
 *        то, что требует семейство: файл определений действий у 1100 не пишется.
 *
 * Конфигурация и SsIr.bin собраны в коде (правило 19): ожидания следуют из раскладки
 * фикстуры, а не из настоящего дампа. Настоящий дамп проверяется отдельной регрессией,
 * которая без `dumps/` пропускается.
 */

#include "configFixtures.h"
#include "dumpFiles.h"
#include "formatFixtures.h"

#include "harmony/core/buttonOwner.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/formats/zipArchive.h"
#include "harmony/core/macro.h"
#include "harmony/core/remoteFamily.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>

using harmony::ConfigDocument;
using harmony::ErrorCode;

namespace {

using Image = std::vector<std::uint8_t>;

void put(Image& image, std::size_t at, std::uint32_t value, int bytes) {
    if (image.size() < at + static_cast<std::size_t>(bytes)) {
        image.resize(at + static_cast<std::size_t>(bytes), 0);
    }
    for (int i = 0; i < bytes; ++i) {
        image[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

// Раскладка SsIr.bin: заголовок, сигналы, несущие, записи, таблицы устройств, корень.
constexpr std::size_t kPress = 0x10;        // нажатие: пауза 500 мс, кадр 9000/4500/560
constexpr std::size_t kHold = 0x20;         // удержание: кадр 9000/2250/560 и точка повтора
constexpr std::size_t kToggleA = 0x40;      // первый вариант toggle: 9000/4500/1120
constexpr std::size_t kToggleB = 0x50;      // второй вариант toggle: 9000/4500/560
constexpr std::size_t kSecond = 0x60;       // команда второго устройства: 9000/2250/1680
constexpr std::size_t kCarrier38 = 0x70;
constexpr std::size_t kCarrier40 = 0x80;
constexpr std::size_t kRecordPress = 0x90;
constexpr std::size_t kRecordHold = 0xA0;
constexpr std::size_t kRecordToggle = 0xB0;
constexpr std::size_t kRecordSecond = 0xD0;
constexpr std::size_t kDevice0 = 0xE0;
constexpr std::size_t kDevice1 = 0xF0;
constexpr std::size_t kRoot = 0x100;

/// SsIr.bin 1100: два устройства, у первого три последовательности (нажатие, удержание, toggle).
Image deviceSequenceFile() {
    Image file(0x110, 0);
    put(file, 0, 1, 2);
    put(file, 2, kRoot, 3);

    const std::uint16_t press[] = {0x7FFF, 0x1B58, 0x8000 | 9000, 4500, 0x8000 | 560, 0x0001, 0x0000};
    for (std::size_t i = 0; i < std::size(press); ++i) put(file, kPress + 2 * i, press[i], 2);

    const std::uint16_t hold[] = {1000, 0x8000 | 9000, 2250, 0x8000 | 560, 0x0001, 0x0000,
                                  0x8000 | 9000, 2250, 0x0001, 0x0000};
    for (std::size_t i = 0; i < std::size(hold); ++i) put(file, kHold + 2 * i, hold[i], 2);

    const std::uint16_t toggleA[] = {0x8000 | 9000, 4500, 0x8000 | 1120, 0x0001, 0x0000};
    for (std::size_t i = 0; i < std::size(toggleA); ++i) put(file, kToggleA + 2 * i, toggleA[i], 2);

    const std::uint16_t toggleB[] = {0x8000 | 9000, 4500, 0x8000 | 560, 0x0001, 0x0000};
    for (std::size_t i = 0; i < std::size(toggleB); ++i) put(file, kToggleB + 2 * i, toggleB[i], 2);

    const std::uint16_t second[] = {0x8000 | 9000, 2250, 0x8000 | 1680, 0x0001, 0x0000};
    for (std::size_t i = 0; i < std::size(second); ++i) put(file, kSecond + 2 * i, second[i], 2);

    put(file, kCarrier38, 0, 1);
    put(file, kCarrier38 + 1, 26316, 3); // 38 кГц
    put(file, kCarrier38 + 4, 13158, 3);
    put(file, kCarrier40, 0, 1);
    put(file, kCarrier40 + 1, 25000, 3); // 40 кГц
    put(file, kCarrier40 + 4, 12500, 3);

    // Запись: число несущих, несущая, число вариантов, варианты (сигнал, точка повтора).
    put(file, kRecordPress, 1, 1);
    put(file, kRecordPress + 1, kCarrier38, 3);
    put(file, kRecordPress + 4, 1, 1);
    put(file, kRecordPress + 5, kPress, 3);
    put(file, kRecordPress + 8, 0, 3);

    put(file, kRecordHold, 1, 1);
    put(file, kRecordHold + 1, kCarrier38, 3);
    put(file, kRecordHold + 4, 1, 1);
    put(file, kRecordHold + 5, kHold, 3);
    put(file, kRecordHold + 8, kHold + 12, 3); // повтор — начало второго сегмента

    put(file, kRecordToggle, 1, 1);
    put(file, kRecordToggle + 1, kCarrier38, 3);
    put(file, kRecordToggle + 4, 2, 1);
    put(file, kRecordToggle + 5, kToggleA, 3);
    put(file, kRecordToggle + 8, 0, 3);
    put(file, kRecordToggle + 14, kToggleB, 3);
    put(file, kRecordToggle + 17, 0, 3);

    put(file, kRecordSecond, 1, 1);
    put(file, kRecordSecond + 1, kCarrier40, 3);
    put(file, kRecordSecond + 4, 1, 1);
    put(file, kRecordSecond + 5, kSecond, 3);
    put(file, kRecordSecond + 8, 0, 3);

    put(file, kDevice0, 0, 1);
    put(file, kDevice0 + 1, 3, 2);
    put(file, kDevice0 + 3, kRecordPress, 3);
    put(file, kDevice0 + 6, kRecordHold, 3);
    put(file, kDevice0 + 9, kRecordToggle, 3);

    put(file, kDevice1, 0, 1);
    put(file, kDevice1 + 1, 1, 2);
    put(file, kDevice1 + 3, kRecordSecond, 3);

    put(file, kRoot, 2, 1);
    put(file, kRoot + 1, kDevice0, 3);
    put(file, kRoot + 4, kDevice1, 3);
    return file;
}

/// UserConfiguration.xml пульта с Device Sequence; индексы PowerToggle — параметры.
std::string deviceSequenceXml(std::string pressDevice = "0", std::string pressSequence = "0",
                              std::string holdDevice = "0", std::string holdSequence = "1") {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<Root>"
           "<Properties><Property name=\"version\">1.0</Property>"
           "<Property name=\"HarmonyTargetRemote\">1100</Property></Properties>"
           "<Controller><Id>0</Id><Type>Device Sequence</Type>"
           "<Presentation><Label>1100</Label></Presentation></Controller>"
           "<Device><Id>100</Id><Type>Television</Type><Manufacturer>Test</Manufacturer>"
           "<Model>Set</Model>"
           "<Presentation><Label>TV</Label></Presentation><Commands>"
           "<Command><Name>PowerToggle</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>" + pressDevice + "</DeviceIndex><SequenceIndex>" + pressSequence +
           "</SequenceIndex></Press>"
           "<Hold><DeviceIndex>" + holdDevice + "</DeviceIndex><SequenceIndex>" + holdSequence +
           "</SequenceIndex></Hold></Data></Command>"
           "<Command><Name>InputTv</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>0</DeviceIndex><SequenceIndex>2</SequenceIndex></Press>"
           "<Hold><DeviceIndex>0</DeviceIndex><SequenceIndex>1</SequenceIndex></Hold></Data>"
           "</Command>"
           "<Command><Name>SecondDevice</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>1</DeviceIndex><SequenceIndex>0</SequenceIndex></Press></Data>"
           "</Command>"
           "</Commands></Device>"
           "<Device><Id>200</Id><Type>Receiver</Type><Manufacturer>Test</Manufacturer>"
           "<Model>Set</Model>"
           "<Presentation><Label>Receiver</Label></Presentation><Commands/>"
           "<ControllerId>0</ControllerId></Device>"
           "</Root>";
}

ConfigDocument openDeviceSequence(std::string xml = deviceSequenceXml(), Image ssIr = deviceSequenceFile()) {
    ConfigDocument::Files files;
    files.userConfiguration = std::move(xml);
    files.ssIr = std::move(ssIr);
    auto document = ConfigDocument::fromFiles(files, "1100");
    EXPECT_TRUE(document) << (document ? "" : document.error().message);
    return std::move(*document);
}

const harmony::model::Command* commandOf(const ConfigDocument& document, const std::string& name) {
    const auto* device = document.model().findDevice("100");
    return device != nullptr ? device->findCommand(name) : nullptr;
}

harmony::formats::Bytes bytesOf(const std::string& text) {
    return {text.begin(), text.end()};
}

/// XML со встроенным ActionList у корня — так пульт 1100 хранит действия кнопок.
std::string deviceSequenceXmlWithActionLists() {
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<Root>"
           "<Properties><Property name=\"version\">1.0</Property>"
           "<Property name=\"HarmonyTargetRemote\">1100</Property></Properties>"
           "<Controller><Id>0</Id><Type>Device Sequence</Type>"
           "<Presentation><Label>1100</Label></Presentation></Controller>"
           "<Device><Id>100</Id><Type>Television</Type><Manufacturer>Test</Manufacturer>"
           "<Model>Set</Model>"
           "<Presentation><Label>TV</Label><ControlGroup name=\"Misc\"><Button>"
           "<Label>Питание</Label><Position>1</Position>"
           "<ActionId>100_PowerToggle_Hold</ActionId></Button></ControlGroup>"
           "</Presentation><Commands>"
           "<Command><Name>PowerToggle</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>0</DeviceIndex><SequenceIndex>0</SequenceIndex></Press>"
           "<Hold><DeviceIndex>0</DeviceIndex><SequenceIndex>1</SequenceIndex></Hold></Data>"
           "</Command>"
           "</Commands></Device>"
           "<ActionList name=\"100_PowerToggle_Hold\"><Action><Target>Device</Target>"
           "<Operation><Name>SendCommand</Name><Parameter name=\"DeviceId\">100</Parameter>"
           "<Parameter name=\"Command\">PowerToggle</Parameter><Parameter name=\"Modifier\">"
           "Hold</Parameter>"
           "</Operation></Action></ActionList>"
           "</Root>";
}

/// Тот же XML без определений действий: кнопка ссылается на действие, которого нет.
std::string deviceSequenceXmlWithoutActionLists() {
    std::string xml = deviceSequenceXmlWithActionLists();
    const auto begin = xml.find("<ActionList");
    const auto end = xml.find("</ActionList>", begin);
    if (begin != std::string::npos && end != std::string::npos) {
        xml.erase(begin, end + std::string("</ActionList>").size() - begin);
    }
    return xml;
}

/**
 * @brief Пакет 1100, как его пишет пульт: XML, SsIr.bin и служебные файлы.
 *
 * ActionLists.xml и IrProto.bin в пакете нет — так же, как в снятой копии. Ожидания теста
 * следуют из этой раскладки, а не из содержимого дампа (правило 19).
 */
harmony::formats::ZipArchive deviceSequenceArchive(const std::string& xml = deviceSequenceXmlWithActionLists()) {
    constexpr std::uint32_t kTime = 1'700'000'000;
    harmony::formats::ZipArchive archive;
    const auto add = [&](const std::string& name, std::uint32_t mode, const harmony::formats::Bytes& content) {
        archive.entries.push_back(harmony::formats::makeEntry(name, mode, content, kTime));
    };
    add("userconfig/", 040775, {});
    add("userconfig/UserConfiguration.xml", 0100775, bytesOf(xml));
    add("userconfig/RamInitialise.bin", 0100775, {1, 2, 3, 4});
    add("userconfig/SsRf.bin", 0100775, {5, 6, 7});
    add("userconfig/SsIr.bin", 0100775, deviceSequenceFile());
    add(".version", 0100666, bytesOf("0x04 0x00 0x00 0x00\r\n"));
    add("platformconfig/", 040777, {});
    add("platformconfig/system_volume.dat", 0100600, {8});
    return archive;
}

/// Архив внутри .EZHex без утверждений: тест сам решает, пропускать файл или проверять.
harmony::formats::ZipArchive sourceArchive(const harmony::formats::Bytes& bytes) {
    auto container = harmony::formats::parseEzHex(bytes);
    if (!container) {
        return {};
    }
    auto zip = harmony::formats::readZip(container->payload);
    return zip ? std::move(*zip) : harmony::formats::ZipArchive{};
}

/// Пакет фикстуры как файл .EZHex: архив плюс заголовок контейнера.
harmony::formats::Bytes deviceSequencePacket() {
    harmony::formats::EzHex file;
    file.identity = {11, 63};
    file.payload = harmony::formats::writeZip(deviceSequenceArchive());
    return *harmony::formats::writeEzHex(file);
}

harmony::formats::ZipArchive readArchive(const harmony::formats::Bytes& bytes) {
    auto container = harmony::formats::parseEzHex(bytes);
    EXPECT_TRUE(container) << (container ? "" : container.error().message);
    if (!container) {
        return {};
    }
    auto archive = harmony::formats::readZip(container->payload);
    EXPECT_TRUE(archive) << (archive ? "" : archive.error().message);
    return archive ? std::move(*archive) : harmony::formats::ZipArchive{};
}

std::vector<std::string> namesOf(const harmony::formats::ZipArchive& archive) {
    std::vector<std::string> names;
    for (const auto& entry : archive.entries) {
        names.push_back(entry.name);
    }
    return names;
}

/// Модель без учёта порядка свойств верхнего уровня: писатель ставит ProtocolCacheHash первым.
harmony::model::RemoteConfig normalized(harmony::model::RemoteConfig model) {
    std::ranges::sort(model.properties);
    return model;
}

harmony::formats::Bytes contentOf(const harmony::formats::ZipArchive& archive, const std::string& name) {
    const auto* entry = archive.find(name);
    if (entry == nullptr) {
        return {};
    }
    auto content = harmony::formats::entryContent(*entry);
    EXPECT_TRUE(content) << (content ? "" : content.error().message);
    return content ? std::move(*content) : harmony::formats::Bytes{};
}

std::string textOfContent(const harmony::formats::ZipArchive& archive, const std::string& name) {
    const harmony::formats::Bytes content = contentOf(archive, name);
    return std::string(content.begin(), content.end());
}

} // namespace

TEST(DeviceSequence, FamilyDataNamesTheIrStorage) {
    const auto* family = harmony::remoteFamily(11);
    ASSERT_TRUE(family);
    EXPECT_EQ(family->irStorage, harmony::IrStorage::DeviceSequence);

    // Остальные описанные семейства хранят команды протоколом и записанным сигналом 900.
    for (const int architecture : {8, 9, 10, 12, 14, 15, 16, 17}) {
        const auto* other = harmony::remoteFamily(architecture);
        ASSERT_TRUE(other) << architecture;
        EXPECT_EQ(other->irStorage, harmony::IrStorage::ProtocolCode) << architecture;
    }
}

TEST(DeviceSequence, FamilyDataNamesTheActionStorage) {
    const auto* family = harmony::remoteFamily(11);
    ASSERT_TRUE(family);
    // В снятой копии 1100 файла нет: определения действий лежат внутри UserConfiguration.xml.
    EXPECT_EQ(family->actionStorage, harmony::ActionStorage::EmbeddedInUserConfiguration);

    // 900: файл нужен — в нём 507 определений, в UserConfiguration.xml только ссылки кнопок.
    for (const int architecture : {8, 9, 10, 12, 14, 15, 16, 17}) {
        const auto* other = harmony::remoteFamily(architecture);
        ASSERT_TRUE(other) << architecture;
        EXPECT_EQ(other->actionStorage, harmony::ActionStorage::SeparateFile) << architecture;
    }
}

TEST(DeviceSequence, CommandKeepsControllerAndPressHoldReferences) {
    const auto document = openDeviceSequence();
    const auto* command = commandOf(document, "PowerToggle");
    ASSERT_NE(command, nullptr);
    EXPECT_EQ(command->controllerId, 0);
    ASSERT_TRUE(command->press);
    EXPECT_EQ(command->press->device, 0);
    EXPECT_EQ(command->press->sequence, 0);
    ASSERT_TRUE(command->hold);
    EXPECT_EQ(command->hold->device, 0);
    EXPECT_EQ(command->hold->sequence, 1);

    const auto* second = commandOf(document, "SecondDevice");
    ASSERT_NE(second, nullptr);
    ASSERT_TRUE(second->press);
    EXPECT_EQ(second->press->device, 1);
    EXPECT_FALSE(second->hold);
}

TEST(DeviceSequence, PressSignalComesFromTheSequenceTable) {
    const auto document = openDeviceSequence();
    const auto details = document.commandDetails("100", "PowerToggle");
    ASSERT_TRUE(details) << details.error().message;
    EXPECT_TRUE(details->learned);
    EXPECT_TRUE(details->deviceSequence);
    EXPECT_EQ(details->signal.frequency, 38000u);
    EXPECT_EQ(details->signal.durations, (std::vector<int>{9000, -4500, 560}));
}

TEST(DeviceSequence, HoldSignalComesFromItsOwnSequence) {
    const auto document = openDeviceSequence();
    const auto details = document.commandDetails("100", "PowerToggle");
    ASSERT_TRUE(details) << details.error().message;
    ASSERT_TRUE(details->holdSignal);
    EXPECT_EQ(details->holdSignal->durations, (std::vector<int>{9000, -2250, 560}));
    EXPECT_NE(details->signal.durations, details->holdSignal->durations);
}

TEST(DeviceSequence, DeviceIndexChoosesAnotherDeviceTable) {
    const auto document = openDeviceSequence();
    const auto details = document.commandDetails("100", "SecondDevice");
    ASSERT_TRUE(details) << details.error().message;
    EXPECT_EQ(details->signal.frequency, 40000u);
    EXPECT_EQ(details->signal.durations, (std::vector<int>{9000, -2250, 1680}));
}

TEST(DeviceSequence, ToggleVariantsAndRepeatPointAreKept) {
    const auto document = openDeviceSequence();
    const auto toggle = document.commandSequence("100", "InputTv");
    ASSERT_TRUE(toggle) << toggle.error().message;
    ASSERT_EQ(toggle->variants.size(), 2u);
    EXPECT_EQ(toggle->variants[0].words.front(), 0x8000 | 9000);
    EXPECT_NE(toggle->variants[0].words, toggle->variants[1].words);

    const auto hold = document.commandSequence("100", "PowerToggle", true);
    ASSERT_TRUE(hold) << hold.error().message;
    ASSERT_EQ(hold->variants.size(), 1u);
    ASSERT_TRUE(hold->variants[0].repeatAt);
    EXPECT_EQ(*hold->variants[0].repeatAt, 6u);
}

TEST(DeviceSequence, BrokenDeviceIndexIsADomainError) {
    const auto document = openDeviceSequence(deviceSequenceXml("2"));
    const auto details = document.commandDetails("100", "PowerToggle");
    ASSERT_FALSE(details);
    EXPECT_EQ(details.error().code, ErrorCode::Format);
    EXPECT_NE(details.error().message.find("device 2"), std::string::npos) << details.error().message;
}

TEST(DeviceSequence, BrokenSequenceIndexIsADomainError) {
    const auto document = openDeviceSequence(deviceSequenceXml("0", "9"));
    const auto details = document.commandDetails("100", "PowerToggle");
    ASSERT_FALSE(details);
    EXPECT_EQ(details.error().code, ErrorCode::Format);
    EXPECT_NE(details.error().message.find("sequence 9"), std::string::npos) << details.error().message;
}

TEST(DeviceSequence, BrokenHoldIndexIsADomainError) {
    const auto document = openDeviceSequence(deviceSequenceXml("0", "0", "0", "9"));
    const auto details = document.commandDetails("100", "PowerToggle");
    ASSERT_FALSE(details);
    EXPECT_EQ(details.error().code, ErrorCode::Format);
    EXPECT_NE(details.error().message.find("hold"), std::string::npos) << details.error().message;
    EXPECT_NE(details.error().message.find("sequence 9"), std::string::npos) << details.error().message;
}

TEST(DeviceSequence, CheckDoesNotDemandIrProto) {
    const auto document = openDeviceSequence();
    EXPECT_TRUE(document.checkIrData());

    for (const auto& problem : document.check()) {
        EXPECT_EQ(problem.what.message.find("IrProto"), std::string::npos)
            << "unexpected IrProto problem: " << problem.what.message;
    }
}

TEST(DeviceSequence, MissingSsIrIsADomainError) {
    const auto document = openDeviceSequence(deviceSequenceXml(), {});
    const auto details = document.commandDetails("100", "PowerToggle");
    ASSERT_FALSE(details);
    EXPECT_EQ(details.error().code, ErrorCode::Format);
    EXPECT_NE(details.error().message.find("SsIr.bin"), std::string::npos) << details.error().message;

    const auto checked = document.checkIrData();
    ASSERT_FALSE(checked);
    EXPECT_NE(checked.error().message.find("SsIr.bin"), std::string::npos) << checked.error().message;
}

TEST(DeviceSequence, IrEditsAreRejected) {
    auto document = openDeviceSequence();
    const harmony::ir::IrSignal signal{38000, {9000, -4500, 560}};

    const auto learned = document.learnCommand("100", "New", signal);
    ASSERT_FALSE(learned);
    EXPECT_EQ(learned.error().code, ErrorCode::Unsupported);

    const auto protocol = document.setProtocolCommand("100", "New", "NEC", 0x04, 0x08);
    ASSERT_FALSE(protocol);
    EXPECT_EQ(protocol.error().code, ErrorCode::Unsupported);

    const auto copied = document.copyCommands("100", "200", {"PowerToggle"});
    ASSERT_FALSE(copied);
    EXPECT_EQ(copied.error().code, ErrorCode::Unsupported);

    // Источник — обычная конфигурация 900: перенос ИК в Device Sequence тоже запрещён.
    ConfigDocument::Files sourceFiles = harmony::test::codeTables();
    sourceFiles.userConfiguration = harmony::test::kConfigXml;
    auto source = ConfigDocument::fromFiles(sourceFiles, "900");
    ASSERT_TRUE(source) << source.error().message;
    const auto imported = document.importDevice(*source, harmony::test::kTvId);
    ASSERT_FALSE(imported);
    EXPECT_EQ(imported.error().code, ErrorCode::Unsupported);
}

// ——— D2: экспорт пакета 1100 без потери исходных данных ———

TEST(DeviceSequence, ExportKeepsThePacketFileSet) {
    const harmony::formats::ZipArchive source = deviceSequenceArchive();
    const harmony::formats::Bytes packet = deviceSequencePacket();

    auto document = ConfigDocument::fromEzHex(packet, "1100");
    ASSERT_TRUE(document) << document.error().message;

    const auto bytes = document->toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;

    // Файл попадает в пакет только если он был в исходном: пульт 1100 ActionLists.xml не пишет.
    const auto archive = readArchive(*bytes);
    EXPECT_EQ(archive.find("userconfig/ActionLists.xml"), nullptr);
    EXPECT_EQ(namesOf(archive), namesOf(source));
}

TEST(DeviceSequence, ExportKeepsUnknownFilesByteForByte) {
    const harmony::formats::ZipArchive source = deviceSequenceArchive();

    auto document = ConfigDocument::fromEzHex(deviceSequencePacket(), "1100");
    ASSERT_TRUE(document) << document.error().message;

    const auto bytes = document->toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;
    const auto archive = readArchive(*bytes);

    for (const char* name : {"userconfig/RamInitialise.bin", "userconfig/SsRf.bin",
                             "platformconfig/system_volume.dat", ".version"}) {
        EXPECT_EQ(contentOf(archive, name), contentOf(source, name)) << name;
    }
    // Команды Device Sequence — в том же SsIr.bin, что и в исходном пакете.
    EXPECT_EQ(contentOf(archive, "userconfig/SsIr.bin"), contentOf(source, "userconfig/SsIr.bin"));
    EXPECT_EQ(archive.find("userconfig/IrProto.bin"), nullptr);
}

TEST(DeviceSequence, ReopenedExportKeepsModelAndSequences) {
    auto document = ConfigDocument::fromEzHex(deviceSequencePacket(), "1100");
    ASSERT_TRUE(document) << document.error().message;

    const auto bytes = document->toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;
    auto reopened = ConfigDocument::fromEzHex(*bytes, "1100");
    ASSERT_TRUE(reopened) << reopened.error().message;

    const auto* device = reopened->model().findDevice("100");
    ASSERT_NE(device, nullptr);
    EXPECT_EQ(device->label, "TV");
    const auto* command = device->findCommand("PowerToggle");
    ASSERT_NE(command, nullptr);
    ASSERT_TRUE(command->press);
    EXPECT_EQ(command->press->device, 0);
    EXPECT_EQ(command->press->sequence, 0);

    const auto details = reopened->commandDetails("100", "PowerToggle");
    ASSERT_TRUE(details) << details.error().message;
    EXPECT_TRUE(details->deviceSequence);
    EXPECT_EQ(details->signal.durations, (std::vector<int>{9000, -4500, 560}));
}

TEST(DeviceSequence, SaveAddsEmbeddedActionListForEveryButton) {
    harmony::test::TempFolder temp("embedded-actions-add");
    auto document = ConfigDocument::fromXml(deviceSequenceXmlWithoutActionLists(), "1100");
    ASSERT_TRUE(document) << document.error().message;
    ASSERT_TRUE(document->saveAs(temp.path()));

    const std::string saved = harmony::test::readText(temp.path() / "UserConfiguration.xml");
    EXPECT_NE(saved.find("<ActionList name=\"100_PowerToggle_Hold\">"), std::string::npos) << saved;
    EXPECT_NE(saved.find("<Parameter name=\"DeviceId\">100</Parameter>"), std::string::npos);
    EXPECT_NE(saved.find("<Parameter name=\"Command\">PowerToggle</Parameter>"), std::string::npos);
    EXPECT_NE(saved.find("<Parameter name=\"Modifier\">Hold</Parameter>"), std::string::npos);
    EXPECT_TRUE(saved.ends_with("</ActionList></Root>")) << "определение добавлено в конец корня";
    // Определения действий лежат внутри UserConfiguration.xml — отдельного файла нет.
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "ActionLists.xml"));
}

TEST(DeviceSequence, SaveDropsOwnEmbeddedActionListsWithoutButtons) {
    std::string xml = deviceSequenceXmlWithActionLists();
    const auto at = xml.rfind("</Root>");
    ASSERT_NE(at, std::string::npos);
    const std::string stale =
        "<ActionList name=\"100_Text_Hold\"><Action><Target>Device</Target>"
        "<Operation><Name>SendCommand</Name><Parameter name=\"DeviceId\">100</Parameter>"
        "<Parameter name=\"Command\">Text</Parameter><Parameter name=\"Modifier\">Hold</Parameter>"
        "</Operation></Action></ActionList>";
    const std::string foreign = "<ActionList name=\"custom_definition\"/>";
    xml.insert(at, stale + foreign);

    harmony::test::TempFolder temp("embedded-actions-drop");
    auto document = ConfigDocument::fromXml(xml, "1100");
    ASSERT_TRUE(document) << document.error().message;
    ASSERT_TRUE(document->saveAs(temp.path()));

    const std::string saved = harmony::test::readText(temp.path() / "UserConfiguration.xml");
    EXPECT_EQ(saved.find("100_Text_Hold"), std::string::npos)
        << "своё определение без кнопки убрано";
    EXPECT_NE(saved.find("custom_definition"), std::string::npos)
        << "имя другого вида не трогаем: его назначение неизвестно";
    EXPECT_NE(saved.find("<ActionList name=\"100_PowerToggle_Hold\">"), std::string::npos)
        << "определение используемой кнопки осталось";
}

TEST(DeviceSequence, ExportAfterEditKeepsEmbeddedActionLists) {
    const harmony::formats::ZipArchive source = deviceSequenceArchive();

    auto document = ConfigDocument::fromEzHex(deviceSequencePacket(), "1100");
    ASSERT_TRUE(document) << document.error().message;

    // Правка подписи: XML пересобирается из дерева, поэтому узел ActionList должен в нём остаться.
    ASSERT_TRUE(document->setDeviceLabel("100", "Телевизор"));
    const auto bytes = document->toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;

    const auto archive = readArchive(*bytes);
    const std::string xml = textOfContent(archive, "userconfig/UserConfiguration.xml");
    EXPECT_NE(xml.find("<ActionList name=\"100_PowerToggle_Hold\">"), std::string::npos) << xml;
    EXPECT_NE(xml.find("Телевизор"), std::string::npos) << xml;
    // Служебные файлы правка подписи не затрагивает.
    EXPECT_EQ(contentOf(archive, "userconfig/SsIr.bin"), contentOf(source, "userconfig/SsIr.bin"));
    EXPECT_EQ(namesOf(archive), namesOf(source));
}

TEST(DeviceSequence, ProjectFileKeepsEmbeddedActionLists) {
    std::string xml = deviceSequenceXmlWithActionLists();
    const auto at = xml.rfind("</Root>");
    ASSERT_NE(at, std::string::npos);
    const std::string foreign = "<ActionList name=\"custom_definition\"/>";
    xml.insert(at, foreign);

    auto document = ConfigDocument::fromXml(xml, "1100");
    ASSERT_TRUE(document) << document.error().message;
    const auto json = document->toProjectJson();
    ASSERT_TRUE(json) << json.error().message;
    EXPECT_NE(json->find("embeddedActionLists"), std::string::npos)
        << "проект v2 хранит вложенные определения отдельно";

    auto reopened = ConfigDocument::fromProjectJson(*json);
    ASSERT_TRUE(reopened) << reopened.error().message;
    harmony::test::TempFolder temp("embedded-project");
    ASSERT_TRUE(reopened->saveAs(temp.path()));
    const std::string saved = harmony::test::readText(temp.path() / "UserConfiguration.xml");
    EXPECT_NE(saved.find("custom_definition"), std::string::npos)
        << "вложенное определение пережило проект";
}

// Регрессия на настоящих пакетах (dumps/, не в git — правило 19): экспорт без правок
// сохраняет набор файлов и их содержимое, включая файлы, которых программа не знает.
// P9: UserConfiguration.xml больше не хранится текстом, поэтому сравнивается модель,
// остальные файлы — по-прежнему байт в байт. Файлы, которые программа отвергает
// (повреждённый контейнер), проверяет ezhexTest.
TEST(DeviceSequence, RealDumpExportKeepsEveryFileAndConfiguration) {
    std::vector<std::filesystem::path> dumps = harmony::test::dumpFiles("EZHex", "*.EZHex");
    const auto sequence = harmony::test::dumpFiles("Json/1100", "*.EZHex");
    dumps.insert(dumps.end(), sequence.begin(), sequence.end());
    if (dumps.empty()) GTEST_SKIP() << "dumps/ нет — только на машине владельца";

    std::size_t checked = 0;
    for (const auto& path : dumps) {
        const harmony::formats::Bytes source = harmony::test::readFile(path);
        auto document = ConfigDocument::fromEzHex(source, path.stem().string());
        if (!document) {
            continue;
        }

        const auto exported = document->toEzHex(false);
        ASSERT_TRUE(exported) << path.string() << ": " << exported.error().message;

        const harmony::formats::ZipArchive before = sourceArchive(source);
        if (before.entries.empty()) {
            continue; // двоичный образ без ZIP-архива — не пакет конфигурации
        }

        const auto container = harmony::formats::parseEzHex(source);
        const auto written = harmony::formats::parseEzHex(*exported);
        EXPECT_TRUE(written->identity.sameModel(container->identity)) << path.string();

        const harmony::formats::ZipArchive after = sourceArchive(*exported);
        EXPECT_EQ(namesOf(after), namesOf(before)) << path.string();
        for (const auto& entry : before.entries) {
            if (entry.name == "userconfig/UserConfiguration.xml") {
                const auto expected = harmony::formats::parseUserConfiguration(
                    textOfContent(before, entry.name));
                const auto actual = harmony::formats::parseUserConfiguration(
                    textOfContent(after, entry.name));
                ASSERT_TRUE(expected) << path.string() << ": " << expected.error().message;
                ASSERT_TRUE(actual) << path.string() << ": " << actual.error().message;
                EXPECT_EQ(normalized(*actual), normalized(*expected)) << path.string();
                continue;
            }
            EXPECT_EQ(contentOf(after, entry.name), contentOf(before, entry.name))
                << path.string() << " " << entry.name;
        }
        ++checked;
    }
    EXPECT_GT(checked, 0U) << "в дампах нет ZIP-пакетов";
}

// Два экспорта одного дампа: без правок и с одной изменённой подписью. Отличаться должен
// только UserConfiguration.xml — файл тот же, набор файлов тот же.
TEST(DeviceSequence, RealDumpTwoExportsDifferOnlyInXml) {
    const auto dumps = harmony::test::dumpFiles("Json/1100", "*.EZHex");
    if (dumps.empty()) GTEST_SKIP() << "dumps/ нет — только на машине владельца";

    for (const auto& path : dumps) {
        const harmony::formats::Bytes source = harmony::test::readFile(path);
        auto document = ConfigDocument::fromEzHex(source, "1100");
        ASSERT_TRUE(document) << path.string() << ": " << document.error().message;
        const auto plain = document->toEzHex(false);
        ASSERT_TRUE(plain) << path.string() << ": " << plain.error().message;

        ASSERT_FALSE(document->model().devices.empty()) << path.string();
        const std::string deviceId = document->model().devices.front().id;
        ASSERT_TRUE(document->setDeviceLabel(deviceId, "Проверка D2"))
            << path.string() << ": " << document->setDeviceLabel(deviceId, "Проверка D2").error().message;
        const auto edited = document->toEzHex(false);
        ASSERT_TRUE(edited) << path.string() << ": " << edited.error().message;

        const harmony::formats::ZipArchive before = sourceArchive(*plain);
        if (before.entries.empty()) {
            continue; // двоичный образ без ZIP-архива
        }
        const harmony::formats::ZipArchive after = sourceArchive(*edited);
        EXPECT_EQ(namesOf(after), namesOf(before)) << path.string();

        std::size_t changed = 0;
        for (const auto& entry : before.entries) {
            const harmony::formats::Bytes content = contentOf(after, entry.name);
            if (content != contentOf(before, entry.name)) {
                EXPECT_EQ(entry.name, "userconfig/UserConfiguration.xml") << path.string() << " " << entry.name;
                ++changed;
            }
        }
        EXPECT_EQ(changed, 1U) << path.string();
        EXPECT_NE(textOfContent(after, "userconfig/UserConfiguration.xml").find("Проверка D2"),
                  std::string::npos) << path.string();
    }
}

TEST(DeviceSequence, DeviceSequenceFamilyDoesNotCreateActionListsFile) {
    harmony::test::TempFolder temp("new-project-1100");
    ConfigDocument document = ConfigDocument::createNew("Новый");
    ASSERT_TRUE(document.setTargetRemote("1100"));

    ASSERT_TRUE(document.saveAs(temp.path()));

    // Семейство хранит определения действий внутри UserConfiguration.xml. Отдельный файл
    // пульт не читает, поэтому в сохранённом проекте его быть не должно.
    EXPECT_FALSE(std::filesystem::exists(temp.path() / "ActionLists.xml"));
    for (const char* name : {"UserConfiguration.xml", "IrProto.bin", "SsIr.bin"}) {
        EXPECT_TRUE(std::filesystem::exists(temp.path() / name)) << name;
    }

    const auto bytes = document.toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;
    const auto archive = readArchive(*bytes);
    std::string listed;
    for (const auto& name : namesOf(archive)) {
        listed += (listed.empty() ? "" : ", ") + name;
    }
    EXPECT_EQ(archive.find("userconfig/ActionLists.xml"), nullptr) << listed;
}

TEST(DeviceSequence, ProtocolCodeFamilyStillCreatesActionListsFile) {
    harmony::test::TempFolder temp("new-project-900");
    // Целевая модель нового проекта по умолчанию — 900.
    ConfigDocument document = ConfigDocument::createNew("Новый");

    ASSERT_TRUE(document.saveAs(temp.path()));

    // Для 900 файл нужен: определения действий больше негде сохранить.
    EXPECT_TRUE(std::filesystem::exists(temp.path() / "ActionLists.xml"));
}

TEST(DeviceSequence, ActionListsFileFromTheSourceIsPreserved) {
    harmony::formats::ZipArchive source = deviceSequenceArchive();
    const std::string sourceFile = "<Root><ActionList name=\"100_PowerToggle_Hold\"/></Root>";
    source.entries.push_back(harmony::formats::makeEntry("userconfig/ActionLists.xml", 0100775,
                                                          bytesOf(sourceFile), 1'700'000'000));

    harmony::formats::EzHex packet;
    packet.identity = {11, 63};
    packet.payload = harmony::formats::writeZip(source);
    auto document = ConfigDocument::fromEzHex(*harmony::formats::writeEzHex(packet), "1100");
    ASSERT_TRUE(document) << document.error().message;

    const auto bytes = document->toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;
    const auto archive = readArchive(*bytes);

    // Файл был в источнике — он сохраняется, данные источника не теряются.
    const auto* entry = archive.find("userconfig/ActionLists.xml");
    ASSERT_NE(entry, nullptr);
    EXPECT_NE(textOfContent(archive, "userconfig/ActionLists.xml").find("100_PowerToggle_Hold"),
              std::string::npos);
}

// Файл определений был в источнике — данные не дублируются в UserConfiguration.xml:
// иначе одно и то же действие хранилось бы дважды, а чужой формат переписывался бы молча.
TEST(DeviceSequence, SourceActionListsFileIsNotDuplicatedIntoUserConfiguration) {
    harmony::formats::ZipArchive source =
        deviceSequenceArchive(deviceSequenceXmlWithoutActionLists());
    const std::string sourceFile =
        "<Root><ActionList name=\"100_PowerToggle_Hold\"/></Root>";
    source.entries.push_back(harmony::formats::makeEntry("userconfig/ActionLists.xml", 0100775,
                                                          bytesOf(sourceFile), 1'700'000'000));

    harmony::formats::EzHex packet;
    packet.identity = {11, 63};
    packet.payload = harmony::formats::writeZip(source);
    auto document = ConfigDocument::fromEzHex(*harmony::formats::writeEzHex(packet), "1100");
    ASSERT_TRUE(document) << document.error().message;

    const auto bytes = document->toEzHex(false);
    ASSERT_TRUE(bytes) << bytes.error().message;
    const auto archive = readArchive(*bytes);

    const std::string xml = textOfContent(archive, "userconfig/UserConfiguration.xml");
    EXPECT_EQ(xml.find("<ActionList"), std::string::npos)
        << "определение не добавлено в XML: файл источника остаётся единственным местом";
    EXPECT_NE(textOfContent(archive, "userconfig/ActionLists.xml").find("100_PowerToggle_Hold"),
              std::string::npos);
}

TEST(DeviceSequence, MacroButtonsAreRejectedForDeviceSequenceFamily) {
    auto document = openDeviceSequence();
    const harmony::MacroStep step{"100", harmony::StateStep::press("PowerToggle")};
    const harmony::Macro steps = {{step}};

    // Писателя определений действий в UserConfiguration.xml нет, поэтому шаги макроса
    // сохранить некуда: правка отклоняется, а не создаёт файл, который пульт не прочитает.
    const auto hard = document.setHardMacro(harmony::ButtonOwner::device("100"), "Red", steps);
    ASSERT_FALSE(hard);
    EXPECT_EQ(hard.error().code, ErrorCode::Unsupported);

    const auto soft = document.setSoftMacro(harmony::ButtonOwner::device("100"), 1, "Макрос",
                                            steps);
    ASSERT_FALSE(soft);
    EXPECT_EQ(soft.error().code, ErrorCode::Unsupported);
}
