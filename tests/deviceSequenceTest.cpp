/**
 * @file deviceSequenceTest.cpp
 * @brief D1: команды Device Sequence пульта 1100 — ссылки Press/Hold, сигналы и запрет правок.
 *
 * Конфигурация и SsIr.bin собраны в коде (правило 19): ожидания следуют из раскладки
 * фикстуры, а не из настоящего дампа. Настоящий дамп проверяется отдельной служебной
 * сверкой (см. отчёт D1).
 */

#include "configFixtures.h"
#include "formatFixtures.h"

#include "harmony/core/configDocument.h"
#include "harmony/core/remoteFamily.h"

#include <gtest/gtest.h>

#include <cstdint>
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
           "<Device><Id>100</Id><Type>Television</Type><Manufacturer>Test</Manufacturer><Model>Set</Model>"
           "<Presentation><Label>TV</Label></Presentation><Commands>"
           "<Command><Name>PowerToggle</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>" + pressDevice + "</DeviceIndex><SequenceIndex>" + pressSequence +
           "</SequenceIndex></Press>"
           "<Hold><DeviceIndex>" + holdDevice + "</DeviceIndex><SequenceIndex>" + holdSequence +
           "</SequenceIndex></Hold></Data></Command>"
           "<Command><Name>InputTv</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>0</DeviceIndex><SequenceIndex>2</SequenceIndex></Press>"
           "<Hold><DeviceIndex>0</DeviceIndex><SequenceIndex>1</SequenceIndex></Hold></Data></Command>"
           "<Command><Name>SecondDevice</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>1</DeviceIndex><SequenceIndex>0</SequenceIndex></Press></Data></Command>"
           "</Commands></Device>"
           "<Device><Id>200</Id><Type>Receiver</Type><Manufacturer>Test</Manufacturer><Model>Set</Model>"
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
