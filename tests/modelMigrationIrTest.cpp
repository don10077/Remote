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
