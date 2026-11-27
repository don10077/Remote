/**
 * @file modelMigrationIrTest.cpp
 * @brief X2: писатель последовательностей Device Sequence (1100) и построение
 *        последовательности из сигнала. Тест утверждает решения программы: что писатель
 *        сохраняет, что он отказывается писать и почему. Ожидания — поведение после X2
 *        (правило 9, п. 2: этап А).
 */

#include "harmony/core/error.h"
#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/ir/irSignal.h"
#include "harmony/core/modelMigrationIr.h"

#include <gtest/gtest.h>

#include <optional>
#include <vector>

using harmony::ErrorCode;
using harmony::formats::SsirSequence;
using harmony::formats::SsirSequences;
using harmony::formats::SsirVariant;

namespace {

SsirVariant variant(std::vector<std::uint16_t> words, std::optional<std::size_t> repeatAt) {
    SsirVariant item;
    item.words = std::move(words);
    item.repeatAt = repeatAt;
    return item;
}

SsirSequence sequence(std::uint32_t periodNs, std::uint32_t onNs,
                      std::vector<SsirVariant> variants) {
    SsirSequence item;
    item.carrierPeriodNs = periodNs;
    item.carrierOnNs = onNs;
    item.variants = std::move(variants);
    return item;
}

} // namespace

// Что писатель обязан сохранить: несущую, несколько вариантов и точку повтора внутри
// сигнала. Проверка — чтение обратно тем же читателем.
TEST(ModelMigrationIr, WriterRoundTripKeepsVariantsAndRepeatPoint) {
    SsirSequences table;
    table.devices.push_back({sequence(26316, 160000,
                                      {variant({0x8061, 0x0011, 0x8041}, 1),
                                       variant({0x8061, 0x0011, 0x8041}, std::nullopt)})});
    table.devices.push_back({sequence(40000, 160000, {variant({0x8061, 0x0011}, 0)})});

    const auto bytes = harmony::formats::buildSsirSequences(table);
    ASSERT_TRUE(bytes) << bytes.error().message;

    const auto read = harmony::formats::parseSsirSequences(*bytes);
    ASSERT_TRUE(read) << read.error().message;
    EXPECT_EQ(read->devices, table.devices);
}

// Пустая таблица — не последовательности: писатель не выдаёт файл, который не читается.
TEST(ModelMigrationIr, WriterRefusesEmptyTable) {
    const auto bytes = harmony::formats::buildSsirSequences(SsirSequences{});
    ASSERT_FALSE(bytes);
    EXPECT_EQ(bytes.error().code, ErrorCode::Format);
}

// Повтор, который ссылается на сигнал другой команды, записать нечем: в структуре нет
// ссылки на тот сигнал, только его слова. Писатель называет причину, а не пишет молча.
TEST(ModelMigrationIr, WriterRefusesSharedRepeat) {
    SsirVariant shared = variant({0x8061, 0x0011}, std::nullopt);
    shared.sharedRepeat = {0x8061, 0x0011};

    SsirSequences table;
    table.devices.push_back({sequence(26316, 160000, {shared})});

    const auto bytes = harmony::formats::buildSsirSequences(table);
    ASSERT_FALSE(bytes);
    EXPECT_EQ(bytes.error().code, ErrorCode::Unsupported);
    EXPECT_NE(bytes.error().message.find("shared repeat"), std::string::npos)
        << "в отказе названо, что именно нечем записать";
}

// Пустой вариант нечего передавать — писатель отказывает, а не пишет пустой сигнал.
TEST(ModelMigrationIr, WriterRefusesVariantWithNothingToSend) {
    SsirSequences table;
    table.devices.push_back({sequence(38000, 160000, {variant({}, std::nullopt)})});

    const auto bytes = harmony::formats::buildSsirSequences(table);
    ASSERT_FALSE(bytes);
    EXPECT_EQ(bytes.error().code, ErrorCode::Format);
}

// Сигнал становится одним вариантом; длинная длительность делится на слова, потому что
// подряд идущие слова одного вида пульт складывает. Проверка — чтение обратно.
TEST(ModelMigrationIr, SignalBecomesOneVariantAndSurvivesReadingBack) {
    const harmony::ir::IrSignal signal{38000, {5900, -7300, 1000, -1000}};
    const auto built = harmony::formats::sequenceFromSignal(signal);
    ASSERT_EQ(built.variants.size(), 1U);
    EXPECT_EQ(built.frequency(), 38000U);

    const auto back = harmony::formats::firstFrameSignal(built);
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, signal);

    const harmony::ir::IrSignal longGap{38000, {5900, -65534}};
    const auto longBuilt = harmony::formats::sequenceFromSignal(longGap);
    EXPECT_GT(longBuilt.variants.front().words.size(), 2U) << "длинная пауза делится на слова";
    const auto longBack = harmony::formats::firstFrameSignal(longBuilt);
    ASSERT_TRUE(longBack);
    EXPECT_EQ(*longBack, longGap);
}

// ————— Решения переноса, принятые владельцем 26.11 (тесты написаны до кода) —————

// Общий повтор — решение владельца 27.11: ссылку не переносим, делаем отдельную команду.
// Слова, которые назвал читатель, становятся собственной копией варианта: кадр нажатия,
// пара слов границы сегмента, слова копии. Точка повтора — первое слово после пары, так её
// ставит файл (фикстура `deviceSequenceTest`), поэтому поведение то же и предупреждать не о
// чем. Ссылки в собственном варианте быть не может: писатель её и не пишет.
TEST(ModelMigrationIr, CarriesSharedRepeatWordsAsOwnCopy) {
    const harmony::ir::IrSignal press{38000, {9000, -4500}};
    harmony::SourceCommand command;
    command.name = "VolumeUp";
    command.signal = press;
    command.sharedRepeatWords = {0x8000 | 9000, 2250, 0x0001, 0x0000};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{command});
    ASSERT_EQ(result.size(), 1U);
    EXPECT_TRUE(result[0].warnings.empty()) << "копия собственная — предупреждать не о чем";

    const auto pressWords = harmony::formats::variantFromSignal(press).words;
    ASSERT_EQ(result[0].sequence.variants.size(), 1U);
    const auto& copy = result[0].sequence.variants.front();

    std::vector<std::uint16_t> expected = pressWords;
    expected.push_back(0x0001);
    expected.push_back(0x0000);
    expected.insert(expected.end(), command.sharedRepeatWords.begin(),
                    command.sharedRepeatWords.end());
    EXPECT_EQ(copy.words, expected) << "кадр нажатия, пара границы и слова читателя";
    EXPECT_EQ(copy.repeatAt, pressWords.size() + 2)
        << "точка повтора — слово после пары границы сегмента";
    EXPECT_TRUE(copy.sharedRepeat.empty()) << "ссылки в собственном варианте нет";
}

// Слова читателя для общего повтора есть, а кадра нажатия нет: программу нельзя пустить
// писать молча — она называет причину и не придумывает кадр (правило 9).
TEST(ModelMigrationIr, OwnCopyWarnsWhenTheReaderNamedNoPressFrame) {
    harmony::SourceCommand command;
    command.name = "VolumeUp";
    command.sharedRepeatWords = {0x8000 | 9000, 2250};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{command});
    ASSERT_EQ(result.size(), 1U);
    ASSERT_EQ(result[0].warnings.size(), 1U) << result[0].warning();
    EXPECT_NE(result[0].warning().find("VolumeUp"), std::string::npos) << "названа команда";
    EXPECT_NE(result[0].warning().find("frame"), std::string::npos) << "названо, чего нет";
    EXPECT_TRUE(result[0].sequence.variants.empty())
        << "варианта нет: писатель не получит пустой сигнал";
}

// Бит переключения: вторую фотографию строим только когда протокол знает bit.
TEST(ModelMigrationIr, ToggleVariantBuiltWhenProtocolKnowsTheBit) {
    harmony::SourceCommand cmd;
    cmd.name = "Mute";
    cmd.signal = harmony::ir::IrSignal{38000, {8800, -4400, 1000, -1000}};
    cmd.protocol = "RC5";
    cmd.toggleVariant = harmony::ir::IrSignal{38000, {8800, -4400, 2000, -1000}};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{cmd});
    ASSERT_EQ(result.size(), 1U);
    ASSERT_EQ(result[0].sequence.variants.size(), 2U);
    EXPECT_EQ(result[0].sequence.variants[1].words,
              harmony::formats::variantFromSignal(*cmd.toggleVariant).words);
    EXPECT_TRUE(result[0].warnings.empty());
}

// Фотография без протокола: переносим как есть и предупреждаем, что поведение может
// отличаться — откуда взять бит, программе неоткуда.
TEST(ModelMigrationIr, RawSignalCarriedAsIsWithWarning) {
    harmony::SourceCommand cmd;
    cmd.name = "Recorded";
    cmd.signal = harmony::ir::IrSignal{38000, {5900, -7300}};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{cmd});
    ASSERT_EQ(result.size(), 1U);
    ASSERT_EQ(result[0].warnings.size(), 1U);
    EXPECT_NE(result[0].warning().find("recorded"), std::string::npos)
        << "предупреждение называет, что переносится как есть";
    EXPECT_EQ(result[0].sequence.variants.size(), 1U);
}

// Ссылки Press/Hold получают новые номера цели: номера источника не переиспользуются.
// У 900 одна запись описывает и нажатие, и удержание, поэтому обе ссылки указывают на
// одну последовательность; команда без сигнала ссылок не получает.
TEST(ModelMigrationIr, RemapsCommandReferences) {
    harmony::SourceCommand first;
    first.name = "PowerToggle";
    first.signal = harmony::ir::IrSignal{38000, {9000, -4500, 1000, -1000}};

    harmony::SourceCommand second;
    second.name = "VolumeUp";
    second.signal = harmony::ir::IrSignal{38000, {9000, -2250, 1000, -1000}};

    harmony::SourceCommand empty;
    empty.name = "NoSignal";

    auto result = harmony::mapIrCommands(
        std::vector<harmony::SourceCommand>{first, second, empty});
    harmony::remapCommandReferences(result, 3, 10);

    ASSERT_EQ(result.size(), 3U);
    ASSERT_TRUE(result[0].press);
    ASSERT_TRUE(result[0].hold);
    EXPECT_EQ(result[0].press->device, 3);
    EXPECT_EQ(result[0].press->sequence, 10);
    EXPECT_EQ(result[0].hold->device, 3);
    EXPECT_EQ(result[0].hold->sequence, 10);
    ASSERT_TRUE(result[1].press);
    ASSERT_TRUE(result[1].hold);
    EXPECT_EQ(result[1].press->sequence, 11) << "номер берётся из раскладки цели, а не источника";
    EXPECT_EQ(result[1].hold->sequence, 11);
    EXPECT_FALSE(result[2].press) << "команде без сигнала ссылать не на что";
    EXPECT_FALSE(result[2].hold);
}

// Точка повтора ставится только из данных протокола; её не выдумывают.
TEST(ModelMigrationIr, RepeatPointComesOnlyFromProtocolInfo) {
    harmony::SourceCommand known;
    known.name = "RC6Key";
    known.signal = harmony::ir::IrSignal{38000, {8800, -4400, 1000, -1000}};
    known.protocol = "RC6";
    known.repeatAt = 2;

    harmony::SourceCommand unknown;
    unknown.name = "RawKey";
    unknown.signal = harmony::ir::IrSignal{38000, {5900, -7300}};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{known, unknown});
    EXPECT_EQ(result[0].sequence.variants.front().repeatAt, std::optional<std::size_t>(2));
    EXPECT_EQ(result[1].sequence.variants.front().repeatAt, std::nullopt);
}
