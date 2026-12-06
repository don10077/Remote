/**
 * @file modelMigrationRunTest.cpp
 * @brief X5: служба ядра, которая соединяет читателя, X2, X4 и пакет цели.
 *
 * Тесты написаны до кода и были красными: `harmony/core/modelMigrationRun.h` не
 * существовал — это красное «функции не было», а не красное по поведению. Ожидания
 * следуют из конструкции фикстур (правило 19); настоящие файлы здесь не проверяются.
 */

#include "harmony/core/modelMigrationRun.h"

#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/irTables.h"
#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/formats/zipArchive.h"
#include "harmony/core/ir/nativeProtocol.h"
#include "harmony/core/ir/carrierVm.h"
#include "harmony/core/keyMapping.h"
#include "harmony/core/undo/documentEdit.h"
#include "harmony/core/writePolicy.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using harmony::ConfigDocument;
using harmony::Problem;
using harmony::ErrorCode;
using harmony::formats::Bytes;
using harmony::formats::ZipArchive;
using harmony::MigrationInput;
using harmony::MigrationKind;
using harmony::MigrationOutcome;
using harmony::ScreenCell;

constexpr std::int64_t kTime = 1'700'000'000;

Bytes bytesOf(std::string_view text) { return {text.begin(), text.end()}; }

/// Снимок пульта как .EZHex: заголовок с identity и ZIP с файлами.
Bytes packet(int architecture, int skin, const ZipArchive& archive) {
    harmony::formats::EzHex file;
    file.identity.architecture = architecture;
    file.identity.skin = skin;
    file.payload = harmony::formats::writeZip(archive);
    const auto bytes = harmony::formats::writeEzHex(file);
    EXPECT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    return bytes ? *bytes : Bytes{};
}

ZipArchive with(std::vector<std::pair<std::string, Bytes>> entries) {
    ZipArchive archive;
    for (auto& [name, content] : entries) {
        archive.entries.push_back(harmony::formats::makeEntry(name, 0100775, content, kTime));
    }
    return archive;
}

std::string textOf(const ZipArchive& archive, std::string_view name) {
    const auto* entry = archive.find(std::string(name));
    if (entry == nullptr) {
        return {};
    }
    const auto content = harmony::formats::entryContent(*entry);
    return content ? std::string(content->begin(), content->end()) : std::string();
}

/**
 * @brief Источник (skin 61 → 900): команда по протоколу NEC, команда по протоколу RC5 и,
 *        когда @p losses, выученная команда, сигнала которой в SsIr.bin нет. Кнопка «DVR»
 *        у цели не физическая клавиша, и для неё есть именованная ячейка экрана.
 */
std::unique_ptr<ConfigDocument> sourceDocument(bool losses = false) {
    const auto nec = harmony::ir::nativeCommand("NEC", 4, 8);
    const auto rc5 = harmony::ir::nativeCommand("RC5", 1, 5);
    if (!nec || !rc5) {
        ADD_FAILURE() << "the reader must know these protocols";
        return nullptr;
    }

    harmony::formats::IrTable table;
    table.entries.push_back(nec->protocol);
    table.entries.push_back(rc5->protocol);

    std::string xml =
        "<Root><Properties><Property name=\"version\">1.0</Property></Properties>"
        "<User><Id>0</Id></User>"
        "<Device><Id>100</Id><Type>Television</Type><Manufacturer>Test</Manufacturer>"
        "<Model>Set</Model>"
        "<Presentation><Label>ТВ</Label><ControlGroup name=\"Misc\"><Button name=\"DVR\">"
        "<Label>DVR</Label><Position>3</Position><ActionId>100_Power_Press</ActionId></Button>"
        "</ControlGroup></Presentation><Commands><Command><Name>Power</Name>"
        "<Data><Protocol>0</Protocol>"
        "<Code>" + harmony::ir::codeText(nec->code, 0) + "</Code></Data></Command>"
        "<Command><Name>Volume</Name><Data><Protocol>1</Protocol><Code>"
        + harmony::ir::codeText(rc5->code, 1) + "</Code></Data></Command>";
    if (losses) {
        xml += "<Command><Name>Ghost</Name><Data><Protocol>-1</Protocol>"
               "<Code>0xFFFF0000</Code></Data></Command>";
    }
    xml += "</Commands></Device></Root>";

    const auto source = packet(15, 61, with({
        {"userconfig/UserConfiguration.xml", bytesOf(xml)},
        {"userconfig/IrProto.bin", harmony::formats::writeIrProto(table)},
        {"userconfig/SsIr.bin", harmony::formats::writeSsIr(harmony::formats::IrTable{})},
    }));
    auto document = ConfigDocument::fromEzHex(source, "900");
    if (!document) {
        ADD_FAILURE() << document.error().message;
        return nullptr;
    }
    return std::make_unique<ConfigDocument>(std::move(*document));
}

/// Снимок целевого пульта (skin 63 → 1100): блоки этого экземпляра и файлы данных.
Bytes basePacket(int skin = 63, int architecture = 11) {
    return packet(architecture, skin, with({
        {"userconfig/UserConfiguration.xml", bytesOf(
            "<Root><Properties><Property name=\"version\">1.0</Property>"
            "<Property name=\"ProtocolCacheHash\">0x12345678</Property></Properties>"
            "<User><Id>777</Id></User><Controller><Id>0</Id>"
            "<Type>Device Sequence</Type></Controller>"
            "<Device><Id>1</Id><Presentation><Label>BaseOnly</Label></Presentation></Device>"
            "</Root>")},
        {"userconfig/SsIr.bin", Bytes{1, 0, 0, 0, 0}},
        {"userconfig/SsRf.bin", Bytes{5, 6, 7}},
        {".version", bytesOf("0x04 0x00 0x00 0x00\r\n")},
    }));
}

MigrationInput input(const ConfigDocument& source, const std::string& target,
                     const std::vector<ScreenCell>& cells, const Bytes& base) {
    return MigrationInput{.source = source, .targetModel = target, .profileKeys = {},
                          .deviceCells = cells, .activityCells = {}, .baseEzHex = base};
}

const std::vector<ScreenCell> kDeviceCells = {ScreenCell{"devices", "DVR", 3, false, {}}};

// ————— Фикстура общего повтора (правило 19) —————

// Раскладка SsIr.bin: заголовок, сигнал нажатия, несущая, сигнал общего повтора, запись,
// таблица устройства, корень. Конец сигнала — ближайшая следующая структура пула, поэтому
// сигнал повтора стоит так, чтобы структура начиналась сразу после него: иначе читатель
// прочитал бы его как точку повтора внутри своего сигнала, а не как ссылку на чужую запись.
constexpr std::size_t kSignalPress = 0x10;
constexpr std::size_t kSharedCarrier = 0x20;
constexpr std::size_t kSignalShared = 0x38;
constexpr std::size_t kSharedRecord = 0x40;
constexpr std::size_t kSharedDevice = 0x50;
constexpr std::size_t kSharedRoot = 0x60;

/// Слова кадра нажатия и слова общего повтора; конец сигнала — следующая структура пула.
const std::vector<std::uint16_t> kPressWords = {0x8000 | 9000, 4500, 0x0001, 0x0000};
const std::vector<std::uint16_t> kSharedWords = {0x8000 | 9000, 2250, 0x0001, 0x0000};

void putNumber(Bytes& image, std::size_t at, std::uint32_t value, int size) {
    if (image.size() < at + static_cast<std::size_t>(size)) {
        image.resize(at + static_cast<std::size_t>(size), 0);
    }
    for (int i = 0; i < size; ++i) {
        image[at + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(value >> (8 * i));
    }
}

/// SsIr.bin 1100: одна команда, вариант которой ссылается на сигнал другой записи.
Bytes sharedRepeatFile() {
    Bytes file(kSharedRoot + 4, 0);
    putNumber(file, 0, 1, 2);              // версия
    putNumber(file, 2, kSharedRoot, 3);

    for (std::size_t i = 0; i < kPressWords.size(); ++i) {
        putNumber(file, kSignalPress + 2 * i, kPressWords[i], 2);
    }
    for (std::size_t i = 0; i < kSharedWords.size(); ++i) {
        putNumber(file, kSignalShared + 2 * i, kSharedWords[i], 2);
    }

    putNumber(file, kSharedCarrier, 0, 1);
    putNumber(file, kSharedCarrier + 1, 26316, 3);   // 38 кГц
    putNumber(file, kSharedCarrier + 4, 13158, 3);

    putNumber(file, kSharedRecord, 1, 1);            // одна несущая
    putNumber(file, kSharedRecord + 1, kSharedCarrier, 3);
    putNumber(file, kSharedRecord + 4, 1, 1);        // один вариант
    putNumber(file, kSharedRecord + 5, kSignalPress, 3);
    putNumber(file, kSharedRecord + 8, kSignalShared, 3);   // ссылка на чужой сигнал
    for (int i = 0; i < 3; ++i) {
        putNumber(file, kSharedRecord + 11 + static_cast<std::size_t>(i), 0, 1);
    }

    putNumber(file, kSharedDevice, 0, 1);
    putNumber(file, kSharedDevice + 1, 1, 2);        // одна последовательность
    putNumber(file, kSharedDevice + 3, kSharedRecord, 3);

    putNumber(file, kSharedRoot, 1, 1);
    putNumber(file, kSharedRoot + 1, kSharedDevice, 3);
    return file;
}

/// XML той же команды: устройство 100, последовательность 0, ссылка на запись SsIr.bin.
std::string sharedRepeatXml() {
    return "<Root><Properties><Property name=\"version\">1.0</Property>"
           "<Property name=\"HarmonyTargetRemote\">1100</Property></Properties>"
           "<Controller><Id>0</Id><Type>Device Sequence</Type></Controller>"
           "<Device><Id>100</Id><Type>Television</Type><Manufacturer>Test</Manufacturer>"
           "<Model>Set</Model><Presentation><Label>TV</Label></Presentation><Commands>"
           "<Command><Name>VolumeUp</Name><Data><ControllerId>0</ControllerId>"
           "<Press><DeviceIndex>0</DeviceIndex><SequenceIndex>0</SequenceIndex></Press>"
           "</Data></Command></Commands></Device></Root>";
}

} // namespace

// Семейства, чью конфигурацию писатель собирает, подтверждены файлами: 11 и 15. Для arch 14
// писателя нет, и служба называет причину, а не пишет файл, который не читается.
TEST(ModelMigrationRun, RefusesFamilyWithoutWriter) {
    const auto source = sourceDocument();
    ASSERT_TRUE(source);

    const auto result =
        harmony::runModelMigration(input(*source, "665", kDeviceCells, basePacket()));
    ASSERT_FALSE(result) << "the writer for family 14 does not exist";
    EXPECT_EQ(result.error().code, ErrorCode::Unsupported);
    EXPECT_NE(result.error().message.find("writer"), std::string::npos) << result.error().message;
}

TEST(ModelMigrationRun, ProtocolCodeDestinationHasAnExporter) {
    EXPECT_TRUE(harmony::checkMigrationTarget("900"));
    EXPECT_TRUE(harmony::checkMigrationTarget("1000"));
}

// Основа обязана быть снимком того пульта, на который записывают: снимок 1000 добавил бы
// в файл чужого пользователя и чужой контроллер.
TEST(ModelMigrationRun, RefusesBaseOfAnotherRemote) {
    const auto source = sourceDocument();
    ASSERT_TRUE(source);

    const auto result = harmony::runModelMigration(input(*source, "1100", kDeviceCells,
                                                          basePacket(49, 15)));
    ASSERT_FALSE(result);
    EXPECT_NE(result.error().message.find("1000"), std::string::npos) << result.error().message;
    EXPECT_NE(result.error().message.find("1100"), std::string::npos) << result.error().message;
}

// Факты называет читатель: протокол, точка повтора и бит переключения. Где читатель факт
// не назвал, служба его не придумывает, а пишет причину.
TEST(ModelMigrationRun, FactsComeFromTheReaderAndNothingIsAdded) {
    const auto source = sourceDocument(true);
    ASSERT_TRUE(source);

    harmony::MigrationReport report;
    const auto facts = harmony::readerFacts(*source, report);
    ASSERT_EQ(facts.size(), 1U);
    ASSERT_EQ(facts[0].commands.size(), 3U);

    // NEC: программа протокола знает кадр повтора, но не знает бит переключения.
    const auto& nec = facts[0].commands[0];
    EXPECT_EQ(nec.protocol, std::optional<std::string>("NEC"));
    EXPECT_TRUE(nec.repeatAt.has_value()) << "точка повтора — из данных протокола";
    EXPECT_FALSE(nec.toggleVariant.has_value()) << "для NEC программа бита переключения не даёт";
    // Числа — из исполнения программы протокола NEC (адрес 0x04, команда 0x08):
    // нажатие даёт 69 слов, весь сигнал читателя — 75 слов, то есть кадр повтора
    // начинается словом 69. Служба не придумывает индекс, он назван программой.
    EXPECT_EQ(nec.repeatAt, std::optional<std::size_t>(69));
    EXPECT_EQ(harmony::formats::variantFromSignal(nec.signal).words.size(), 75U);

    // RC5: программа знает позицию бита, поэтому вторая «фотография» есть и она
    // отличается от нажатия — иначе это не бит переключения, а то же самое.
    const auto& rc5 = facts[0].commands[1];
    EXPECT_EQ(rc5.protocol, std::optional<std::string>("RC5"));
    EXPECT_TRUE(rc5.toggleVariant.has_value());
    EXPECT_TRUE(rc5.toggleVariant && *rc5.toggleVariant != rc5.signal);

    // Выученная команда: сигнала в таблице нет — фактов нет, причина названа отчётом.
    const auto& ghost = facts[0].commands[2];
    EXPECT_TRUE(ghost.signal.durations.empty());
    EXPECT_FALSE(ghost.repeatAt.has_value());
    EXPECT_FALSE(ghost.toggleVariant.has_value());
    const auto* item = report.find("Ghost", MigrationKind::Command);
    ASSERT_TRUE(item);
    EXPECT_EQ(item->outcome, MigrationOutcome::Reported);
    EXPECT_TRUE(item->blocks);
}

// Перенесённый пакет открывается тем же читателем: модель цели определена по содержимому,
// команды остались с теми же ссылками, определения семейства пишет в сам XML.
TEST(ModelMigrationRun, SaveReopenKeepsTargetAndBehaviour) {
    const auto source = sourceDocument();
    ASSERT_TRUE(source);

    const auto result =
        harmony::runModelMigration(input(*source, "1100", kDeviceCells, basePacket()));
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_TRUE(result->ready());
    EXPECT_FALSE(result->package.empty());

    const auto container = harmony::formats::parseEzHex(result->package);
    ASSERT_TRUE(container);
    const auto archive = harmony::formats::readZip(container->payload);
    ASSERT_TRUE(archive);
    const auto xml = textOf(*archive, "userconfig/UserConfiguration.xml");
    EXPECT_NE(xml.find("<ActionList"), std::string::npos)
        << "семейство 11 хранит определения внутри UserConfiguration.xml";
    EXPECT_NE(xml.find("<User><Id>777</Id>"), std::string::npos) << "блоки основы остались";
    EXPECT_EQ(archive->find("userconfig/IrProto.bin"), nullptr)
        << "файл исходного формата в пакет цели не попал";

    const auto reopened = ConfigDocument::fromEzHex(result->package, "result");
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->targetRemote(), "1100");
    ASSERT_EQ(reopened->model().devices.size(), 1U);
    EXPECT_EQ(reopened->model().devices[0].label, "ТВ");

    const auto& carried = reopened->model().devices[0].commands;
    ASSERT_EQ(carried.size(), 2U);
    EXPECT_TRUE(carried[0].press.has_value());
    EXPECT_EQ(carried[0].press->device, 0);
    EXPECT_EQ(carried[0].press->sequence, 0);
    EXPECT_TRUE(carried[0].hold.has_value());
    EXPECT_EQ(carried[0].hold->sequence, 1) << "удержание идёт сразу после нажатия той же команды";
    EXPECT_TRUE(carried[1].press.has_value());
    EXPECT_EQ(carried[1].press->sequence, 2) << "чередование press/hold: 0/1, 2/3";
    EXPECT_TRUE(carried[1].hold.has_value());
    EXPECT_EQ(carried[1].hold->sequence, 3);

    for (const auto& problem : reopened->check()) {
        if (problem.severity == Problem::Severity::Error) {
            ADD_FAILURE() << problem.what.message;
        }
    }
}

// Служба не изменяет документ источника: отмена или ошибка оставляет модель, назначения
// и пакет неизменными.
TEST(ModelMigrationRun, CancelKeepsOriginalDocument) {
    const auto source = sourceDocument();
    ASSERT_TRUE(source);
    const std::string before = source->toXml();
    const std::string beforeModel = source->targetRemote();

    const auto result =
        harmony::runModelMigration(input(*source, "1100", kDeviceCells, basePacket()));
    ASSERT_TRUE(result) << result.error().message;

    EXPECT_EQ(source->toXml(), before);
    EXPECT_EQ(source->targetRemote(), beforeModel);
}

TEST(ModelMigrationRun, PreparesAndReopensAnEditableProjectWithoutARemoteBackup) {
    const auto source = sourceDocument();
    ASSERT_TRUE(source);
    const auto run = harmony::runModelMigration(input(*source, "1100", kDeviceCells, {}));
    ASSERT_TRUE(run) << run.error().message;
    ASSERT_TRUE(run->ready());
    ASSERT_FALSE(run->package.empty());

    const auto container = harmony::formats::parseEzHex(run->package);
    ASSERT_TRUE(container);
    EXPECT_EQ(container->identity.skin, -1);
    const auto archive = harmony::formats::readZip(container->payload);
    ASSERT_TRUE(archive);
    EXPECT_EQ(archive->find(".preinstall"), nullptr);
    EXPECT_EQ(archive->find("userconfig/ActionLists.xml"), nullptr);

    const auto project = ConfigDocument::fromEzHex(run->package, "Project");
    ASSERT_TRUE(project) << project.error().message;
    EXPECT_EQ(project->targetRemote(), "1100");
    ASSERT_EQ(project->model().devices.size(), 1U);
    EXPECT_EQ(project->model().devices.front().commands.size(), 2U);
    EXPECT_EQ(harmony::canWriteTo(*project, "1100").verdict, harmony::WriteVerdict::WrongFormat);
    EXPECT_FALSE(project->toEzHex(true, "1100"));

    const auto saved = project->toEzHex(false);
    ASSERT_TRUE(saved) << saved.error().message;
    const auto reopened = ConfigDocument::fromEzHex(*saved, "Reopened");
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->targetRemote(), "1100");
    EXPECT_EQ(harmony::canWriteTo(*reopened).verdict, harmony::WriteVerdict::WrongFormat);
}

// Готовым файл объявляется только когда отчёт ничего не потерял: файл с потерями не
// получает статус готового к записи и не применяется.
TEST(ModelMigrationRun, ReadyOnlyWhenNothingIsLost) {
    const auto source = sourceDocument(true);
    ASSERT_TRUE(source);

    const auto result =
        harmony::runModelMigration(input(*source, "1100", kDeviceCells, basePacket()));
    ASSERT_TRUE(result) << result.error().message;
    EXPECT_FALSE(result->ready());
    EXPECT_TRUE(result->package.empty()) << "файл с потерями не собирается как готовый";
    EXPECT_NE(result->migrated.report.find("Ghost", MigrationKind::Command), nullptr);

    const auto applied = harmony::applyMigration(*source, *result);
    ASSERT_FALSE(applied);
    EXPECT_NE(applied.error().message.find("Ghost"), std::string::npos) << applied.error().message;
}

// Применение и Undo: после применения документ — пульт цели, после Undo возвращаются
// прежняя модель и прежний пакет.
TEST(ModelMigrationRun, UndoRestoresOriginalPackageAndTarget) {
    const auto source = sourceDocument();
    ASSERT_TRUE(source);

    const auto run = harmony::runModelMigration(input(*source, "1100", kDeviceCells, basePacket()));
    ASSERT_TRUE(run) << run.error().message;
    const auto applied = harmony::applyMigration(*source, *run);
    ASSERT_TRUE(applied) << applied.error().message;
    EXPECT_EQ(applied->document.targetRemote(), "1100");

    const auto restored = harmony::undoMigration(*applied);
    ASSERT_TRUE(restored) << restored.error().message;
    EXPECT_EQ(restored->targetRemote(), source->targetRemote());
    const auto own = source->toEzHex(false);
    ASSERT_TRUE(own);
    EXPECT_EQ(applied->originalPackage, *own);
}

TEST(ModelMigrationRun, EditorHistoryRetainsEditsAcrossDocumentReplacement) {
    auto source = sourceDocument();
    ASSERT_TRUE(source);
    const auto deviceId = source->model().devices.front().id;
    harmony::undo::UndoStack history;
    auto edit = harmony::undo::editDocument(*source, "Rename device", [&](ConfigDocument& doc) {
        return doc.setDeviceLabel(deviceId, "Before migration");
    });
    ASSERT_TRUE(edit) << edit.error().message;
    history.push(std::move(*edit));
    const auto original = source->toEzHex(false);
    ASSERT_TRUE(original) << original.error().message;
    const auto run = harmony::runModelMigration(input(*source, "1100", kDeviceCells, basePacket()));
    ASSERT_TRUE(run) << run.error().message;
    ASSERT_FALSE(run->package.empty());
    auto target = ConfigDocument::fromEzHex(run->package, "Target");
    ASSERT_TRUE(target) << target.error().message;

    history.push(harmony::undo::replaceDocument(*source, "Migrate", std::move(*target)));
    EXPECT_EQ(source->targetRemote(), "1100");
    EXPECT_EQ(source->name(), "Target");
    ASSERT_TRUE(history.undo());
    const auto restored = source->toEzHex(false);
    ASSERT_TRUE(restored) << restored.error().message;
    EXPECT_EQ(*restored, *original);
    EXPECT_EQ(source->targetRemote(), "900");
    ASSERT_TRUE(history.undo());
    EXPECT_EQ(source->model().devices.front().label, "ТВ");
    ASSERT_TRUE(history.redo());
    ASSERT_TRUE(history.redo());
    EXPECT_EQ(source->targetRemote(), "1100");
    EXPECT_EQ(source->model().devices.front().label, "Before migration");
}

// Родная запись с общим повтором сохраняется полностью, ссылка становится локальной.
TEST(ModelMigrationRun, SharedRepeatWordsBecomeOwnCopyThroughTheService) {
    ConfigDocument::Files files;
    files.userConfiguration = sharedRepeatXml();
    files.ssIr = sharedRepeatFile();
    const auto source = ConfigDocument::fromFiles(files, "1100");
    ASSERT_TRUE(source) << source.error().message;
    const auto original = source->commandSequence("100", "VolumeUp", false);
    ASSERT_TRUE(original);

    const auto run = harmony::runModelMigration(input(*source, "1100", {}, basePacket()));
    ASSERT_TRUE(run) << run.error().message;
    ASSERT_TRUE(run->ready());
    const auto reopened = ConfigDocument::fromEzHex(run->package, "migrated");
    ASSERT_TRUE(reopened);
    const auto carried = reopened->commandSequence("100", "VolumeUp", false);
    ASSERT_TRUE(carried);
    auto expected = *original;
    auto& variant = expected.variants.front();
    variant.repeatAt = variant.words.size();
    variant.words.insert(variant.words.end(), kSharedWords.begin(), kSharedWords.end());
    variant.sharedRepeat.clear();
    EXPECT_EQ(*carried, expected);
    EXPECT_FALSE(reopened->model().devices.front().commands.front().hold);
}

TEST(ModelMigrationRun, NativeSequencesKeepAllVariantsAndIndependentHoldAfterReopen) {
    using namespace harmony::formats;
    SsirSequence press;
    press.carrierPeriodNs = 26316;
    press.carrierOnNs = 9000;
    press.variants = {SsirVariant{{500, 0x8100, 200, 1, 0}, {}, {}},
                      SsirVariant{{500, 0x8200, 300, 1, 0}, {}, {}}};
    auto hold = press;
    for (auto& variant : hold.variants) {
        variant.words[0] = 50;
        variant.repeatAt = variant.words.size();
        variant.words.insert(variant.words.end(), {0x8300, 400, 1, 0});
    }
    const auto binary = buildSsirSequences(SsirSequences{{{press, hold}}});
    ASSERT_TRUE(binary);
    ConfigDocument::Files files;
    files.ssIr = *binary;
    files.userConfiguration = sharedRepeatXml();
    const auto at = files.userConfiguration.find("</Press>") + 8;
    files.userConfiguration.insert(at,
        "<Hold><DeviceIndex>0</DeviceIndex><SequenceIndex>1</SequenceIndex></Hold>");
    const auto source = ConfigDocument::fromFiles(files, "1100");
    ASSERT_TRUE(source);
    const auto run = harmony::runModelMigration(input(*source, "1100i", {}, {}));
    ASSERT_TRUE(run) << run.error().message;
    ASSERT_TRUE(run->ready());
    const auto reopened = ConfigDocument::fromEzHex(run->package, "native");
    ASSERT_TRUE(reopened);
    const auto actualPress = reopened->commandSequence("100", "VolumeUp", false);
    const auto actualHold = reopened->commandSequence("100", "VolumeUp", true);
    ASSERT_TRUE(actualPress);
    ASSERT_TRUE(actualHold);
    EXPECT_EQ(*actualPress, press);
    EXPECT_EQ(*actualHold, hold);
}

TEST(ModelMigrationRun, ProjectKeepsDisabledCommandsAndTargetSelectionWithoutConversion) {
    auto source = sourceDocument();
    ASSERT_TRUE(source);
    const auto ir = source->documentFiles();
    ASSERT_TRUE(ir);
    ASSERT_TRUE(source->setDeviceNotSent("100", true));
    ASSERT_TRUE(source->setExportTargetRemote("1100"));
    const auto json = source->toProjectJson();
    ASSERT_TRUE(json) << json.error().message;
    auto reopened = ConfigDocument::fromProjectJson(*json);
    ASSERT_TRUE(reopened) << reopened.error().message;
    EXPECT_EQ(reopened->exportTargetRemote(), "1100");
    EXPECT_EQ(reopened->targetRemote(), "900");
    ASSERT_EQ(reopened->model().devices.size(), 1U);
    EXPECT_TRUE(reopened->model().devices.front().notSent);
    EXPECT_EQ(reopened->model().devices.front().commands.size(), 2U);
    auto files = reopened->documentFiles();
    ASSERT_TRUE(files);
    EXPECT_EQ(files->irProto, ir->irProto);
    EXPECT_EQ(files->ssIr, ir->ssIr);
    EXPECT_FALSE(reopened->toEzHex(true));
    ASSERT_TRUE(reopened->setExportTargetRemote("1000"));
    ASSERT_TRUE(reopened->setExportTargetRemote("900"));
    EXPECT_EQ(reopened->documentFiles()->irProto, ir->irProto);
}

TEST(ModelMigrationRun, ProtocolCodeExportPreservesTheNativeProgramsAndCodes) {
    auto source = sourceDocument();
    ASSERT_TRUE(source);
    const auto original = source->documentFiles();
    ASSERT_TRUE(original);
    const auto run = harmony::prepareRemoteExport(input(*source, "1000", kDeviceCells, {}));
    ASSERT_TRUE(run) << run.error().message;
    ASSERT_TRUE(run->ready());
    const auto exported = ConfigDocument::fromEzHex(run->package, "1000");
    ASSERT_TRUE(exported);
    EXPECT_EQ(exported->targetRemote(), "1000");
    const auto files = exported->documentFiles();
    ASSERT_TRUE(files);
    EXPECT_EQ(files->irProto, original->irProto);
    EXPECT_EQ(files->ssIr, original->ssIr);
    for (const auto& cmd : source->model().devices.front().commands) {
        const auto* carried = exported->model().devices.front().findCommand(cmd.name);
        ASSERT_NE(carried, nullptr);
        EXPECT_EQ(carried->protocol, cmd.protocol);
        EXPECT_EQ(carried->code, cmd.code);
    }
    EXPECT_EQ(source->targetRemote(), "900");
}

TEST(ModelMigrationRun, ProjectRejectsUnknownVersionAndCorruptData) {
    auto source = sourceDocument();
    ASSERT_TRUE(source);
    auto json = source->toProjectJson();
    ASSERT_TRUE(json);
    const auto pos = json->find("\"version\": 2");
    ASSERT_NE(pos, std::string::npos);
    json->replace(pos, 12, "\"version\": 3");
    EXPECT_FALSE(ConfigDocument::fromProjectJson(*json));
    EXPECT_FALSE(ConfigDocument::fromProjectJson("{\"format\":\"harmony-project\",\"version\":1}"));
}

TEST(ModelMigrationRun, ReverseReportsTheDeviceAndCommandInsteadOfDiscardingBehaviour) {
    ConfigDocument::Files files;
    files.userConfiguration = sharedRepeatXml();
    files.ssIr = sharedRepeatFile();
    const auto source = ConfigDocument::fromFiles(files, "1100");
    ASSERT_TRUE(source);
    const auto before = source->toXml();
    const auto run = harmony::runModelMigration(input(*source, "900", {}, {}));
    ASSERT_TRUE(run) << run.error().message;
    EXPECT_FALSE(run->ready());
    EXPECT_TRUE(run->package.empty());
    const auto problems = run->migrated.report.reported();
    ASSERT_FALSE(problems.empty());
    EXPECT_NE(problems.front().name.find("VolumeUp"), std::string::npos);
    EXPECT_NE(problems.front().name.find("TV"), std::string::npos);
    EXPECT_EQ(source->toXml(), before);
}

TEST(ModelMigrationRun, ReverseBuildsProtocolTablesAndKeepsEmbeddedActionDefinitions) {
    const auto native = harmony::ir::nativeCommand("NEC", 1, 5);
    ASSERT_TRUE(native);
    const auto tap = harmony::ir::runCarrier(native->protocol, native->code, 0, 0);
    const auto held = harmony::ir::runCarrier(native->protocol, native->code, 0, 1);
    ASSERT_TRUE(tap);
    ASSERT_TRUE(held);
    auto press = harmony::formats::sequenceFromSignal(tap->signal);
    auto hold = press;
    auto& variant = hold.variants.front();
    variant.repeatAt = variant.words.size();
    const auto repeat = harmony::formats::sequenceFromSignal(
        {tap->signal.frequency, held->stageDurations.back()});
    variant.words.insert(variant.words.end(), repeat.variants.front().words.begin(),
                         repeat.variants.front().words.end());
    const auto table = harmony::formats::buildSsirSequences({{{press, hold}}});
    ASSERT_TRUE(table);
    ConfigDocument::Files files;
    files.ssIr = *table;
    files.userConfiguration = sharedRepeatXml();
    const auto pos = files.userConfiguration.find("</Press>") + 8;
    files.userConfiguration.insert(pos,
        "<Hold><DeviceIndex>0</DeviceIndex><SequenceIndex>1</SequenceIndex></Hold>");
    files.userConfiguration.insert(files.userConfiguration.find("</Presentation>"),
        "<ControlGroup name=\"Misc\"><Button><Label>Twice</Label><Position>1</Position>"
        "<ActionId>100_macro_1</ActionId></Button></ControlGroup>");
    files.userConfiguration.insert(files.userConfiguration.find("</Root>"),
        "<ActionList name=\"100_macro_1\"><Action><Target>Device</Target><Operation>"
        "<Name>SendCommand</Name><Parameter name=\"DeviceId\">100</Parameter>"
        "<Parameter name=\"Command\">VolumeUp</Parameter>"
        "<Parameter name=\"Modifier\">Press</Parameter></Operation></Action></ActionList>");
    const auto source = ConfigDocument::fromFiles(files, "1100");
    ASSERT_TRUE(source);
    for (const auto& target : {"900", "1000"}) {
        const auto base = packet(15, std::string_view(target) == "900" ? 61 : 49, with({
            {"userconfig/UserConfiguration.xml", bytesOf(
                "<Root><Properties><Property name=\"version\">1.0</Property>"
                "<Property name=\"ProtocolCacheHash\">old</Property></Properties>"
                "<User><Id>7</Id></User><Controller><Id>0</Id>"
                "<Type>Protocol Code</Type></Controller></Root>")},
        }));
        const auto result = harmony::runModelMigration(input(*source, target, {}, base));
        ASSERT_TRUE(result) << result.error().message;
        std::string diagnostics;
        for (const auto& item : result->migrated.report.reported())
            diagnostics += item.name + ": " + item.reason + "\n";
        for (const auto& problem : result->problems) diagnostics += problem.what.message + "\n";
        ASSERT_TRUE(result->ready()) << diagnostics;
        const auto output = ConfigDocument::fromEzHex(result->package, "reverse");
        ASSERT_TRUE(output);
        EXPECT_EQ(output->targetRemote(), target);
        const auto& command = output->model().devices.front().commands.front();
        EXPECT_FALSE(command.press);
        EXPECT_FALSE(command.hold);
        EXPECT_FALSE(command.code.empty());
        const auto details = output->commandDetails("100", "VolumeUp");
        ASSERT_TRUE(details);

        const auto exported = output->documentFiles();
        ASSERT_TRUE(exported);
        const auto protocols = harmony::formats::parseIrProto(exported->irProto);
        const auto code = harmony::ir::codeBytes(command.code);
        ASSERT_TRUE(protocols);
        EXPECT_EQ(output->model().protocolsHash.value_or(""),
                  harmony::formats::protocolHash(exported->irProto));
        ASSERT_TRUE(code);
        const auto actual = harmony::ir::runCarrier(protocols->entries.at(command.protocol), *code);
        ASSERT_TRUE(actual);
        EXPECT_EQ(actual->signal.durations, tap->signal.durations);
        EXPECT_NE(exported->actionLists.find("name=\"100_macro_1\""), std::string::npos);
    }
}
