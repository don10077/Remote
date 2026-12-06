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
#include "harmony/core/ir/carrierVm.h"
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

// Общий повтор — решение владельца 27.11: ссылку не переносим, слова читателя становятся
// собственной копией. По форме файла 1100 (docs/harmony_pk/ssir-sequences.md) нажатие и
// удержание — две записи: нажатие = кадр и признак конца сегмента, точки повтора у него нет;
// удержание = кадр, признак конца сегмента, слова повтора, и точка повтора — начало сегмента
// повтора. Ссылки в собственном варианте быть не может: писатель её и не пишет.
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
    const std::vector<std::uint16_t> endOfSegment = {0x0001, 0x0000};

    // Запись нажатия: кадр, конец сегмента, повтора нет.
    ASSERT_EQ(result[0].sequence.variants.size(), 1U);
    const auto& pressRecord = result[0].sequence.variants.front();
    std::vector<std::uint16_t> pressExpected = pressWords;
    pressExpected.insert(pressExpected.end(), endOfSegment.begin(), endOfSegment.end());
    EXPECT_EQ(pressRecord.words, pressExpected) << "кадр нажатия и признак конца сегмента";
    EXPECT_EQ(pressRecord.repeatAt, std::nullopt) << "в записи нажатия точки повтора нет";

    // Запись удержания: тот же кадр, конец сегмента и слова читателя; точка повтора —
    // начало сегмента повтора, то есть слово после пары.
    ASSERT_EQ(result[0].holdSequence.variants.size(), 1U);
    const auto& holdRecord = result[0].holdSequence.variants.front();
    std::vector<std::uint16_t> holdExpected = pressExpected;
    holdExpected.insert(holdExpected.end(), command.sharedRepeatWords.begin(),
                        command.sharedRepeatWords.end());
    EXPECT_EQ(holdRecord.words, holdExpected) << "кадр нажатия, пара границы и слова читателя";
    EXPECT_EQ(holdRecord.repeatAt, pressWords.size() + 2)
        << "точка повтора — первое слово после пары границы сегмента";
    EXPECT_TRUE(holdRecord.sharedRepeat.empty()) << "ссылки в собственном варианте нет";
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

// Бит переключения: вторую фотографию строим только когда протокол знает bit. Варианты — по
// одному на состояние toggle, в порядке, который играет прошивка (docs/harmony_pk/ssir-sequences.md);
// каждый сегмент заканчивается признаком конца, и в записи нажатия точки повтора нет.
TEST(ModelMigrationIr, ToggleVariantBuiltWhenProtocolKnowsTheBit) {
    harmony::SourceCommand cmd;
    cmd.name = "Mute";
    cmd.signal = harmony::ir::IrSignal{38000, {8800, -4400, 1000, -1000}};
    cmd.protocol = "RC5";
    cmd.toggleVariant = harmony::ir::IrSignal{38000, {8800, -4400, 2000, -1000}};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{cmd});
    ASSERT_EQ(result.size(), 1U);
    ASSERT_EQ(result[0].sequence.variants.size(), 2U) << "по одному варианту на состояние toggle";

    const std::vector<std::uint16_t> endOfSegment = {0x0001, 0x0000};
    auto expected = harmony::formats::variantFromSignal(cmd.signal).words;
    expected.insert(expected.end(), endOfSegment.begin(), endOfSegment.end());
    EXPECT_EQ(result[0].sequence.variants[0].words, expected) << "кадр и признак конца сегмента";

    auto toggle = harmony::formats::variantFromSignal(*cmd.toggleVariant).words;
    toggle.insert(toggle.end(), endOfSegment.begin(), endOfSegment.end());
    EXPECT_EQ(result[0].sequence.variants[1].words, toggle);
    EXPECT_EQ(result[0].sequence.variants[1].repeatAt, std::nullopt)
        << "нажатие не повторяется: повтор описывает запись удержания";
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

// Ссылки Press/Hold получают новые номера цели. Нумерация чередует нажатие и удержание
// одной команды (10/11, 12/13): прошивка 1100 молчит на последовательностях с большим
// локальным номером (замер: 144 играет, 205 молчит), а родной порядок «сначала все
// нажатия, затем удержания» сажает hold за этот предел. Номера источника не
// переиспользуются; команда без сигнала ссылок не получает.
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
    EXPECT_EQ(result[0].hold->sequence, 11) << "удержание идёт сразу после нажатия той же команды";
    ASSERT_TRUE(result[1].press);
    ASSERT_TRUE(result[1].hold);
    EXPECT_EQ(result[1].press->sequence, 12) << "номер берётся из раскладки цели, а не источника";
    EXPECT_EQ(result[1].hold->sequence, 13);
    EXPECT_FALSE(result[2].press) << "команде без сигнала ссылать не на что";
    EXPECT_FALSE(result[2].hold);
}

// У 1100 точка повтора есть у каждой холд-последовательности и ни у одной записи нажатия
// (замер по родному файлу: 228 из 228 холдов). Если протокол повтора не назвал, повторяем
// сам кадр: без точки прошивка молчит на кнопке `_Hold`. Нажатие по-прежнему не повторяется.
TEST(ModelMigrationIr, HoldAlwaysCarriesARepeatPoint) {
    harmony::SourceCommand known;
    known.name = "RC6Key";
    known.signal = harmony::ir::IrSignal{38000, {8800, -4400, 1000, -1000}};
    known.protocol = "RC6";
    known.repeatAt = 2;

    harmony::SourceCommand unknown;
    unknown.name = "RawKey";
    unknown.signal = harmony::ir::IrSignal{38000, {5900, -7300}};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{known, unknown});
    EXPECT_EQ(result[0].sequence.variants.front().repeatAt, std::nullopt)
        << "в записи нажатия точки повтора нет";
    EXPECT_EQ(result[0].holdSequence.variants.front().repeatAt, std::optional<std::size_t>(2 + 2))
        << "два слова кадра плюс признак конца сегмента";
    EXPECT_EQ(result[1].sequence.variants.front().repeatAt, std::nullopt);
    const auto rawWords = harmony::formats::variantFromSignal(unknown.signal).words;
    EXPECT_EQ(result[1].holdSequence.variants.front().repeatAt,
              std::optional<std::size_t>(rawWords.size() + 2))
        << "протокол не назвал повтор — кадр повторяется сам, точка стоит после первого сегмента";
    EXPECT_EQ(result[1].holdSequence.variants.front().words.size(), 2 * (rawWords.size() + 2))
        << "сегмент кадра и сегмент повтора";
}

// Сгенерированный сигнал протокола, у которого повтор — тот же кадр (Denon/Kaseikyo), уже
// содержит кадр несколько раз. Без названной точки повторяем один кадр, а не весь сигнал:
// так запись удержания остаётся короткой, как у родных файлов.
TEST(ModelMigrationIr, RepeatOfARepeatedFrameIsOneFrame) {
    harmony::SourceCommand command;
    command.name = "PowerOn";
    command.signal = harmony::ir::IrSignal{38000, {9000, -4500, 1000, -1000,
                                                   9000, -4500, 1000, -1000,
                                                   9000, -4500, 1000, -1000}};

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{command});
    ASSERT_EQ(result.size(), 1U);
    const auto words = harmony::formats::variantFromSignal(command.signal).words;
    ASSERT_EQ(words.size(), 12U);
    const std::vector<std::uint16_t> frame(words.begin(), words.begin() + 4);

    const auto& press = result[0].sequence.variants.front();
    EXPECT_EQ(press.words.size(), words.size() + 2)
        << "нажатие остаётся полным сигналом: поведение кнопки не меняется";
    EXPECT_EQ(press.repeatAt, std::nullopt);

    const auto& hold = result[0].holdSequence.variants.front();
    ASSERT_TRUE(hold.repeatAt) << "у холда точки повтора нет только тогда, когда нет кадра";
    EXPECT_EQ(hold.repeatAt, std::optional<std::size_t>(words.size() + 2));
    EXPECT_EQ(hold.words.size(), words.size() + 2 + frame.size() + 2)
        << "сегмент кадра и один кадр повтора, а не весь сигнал";
}

// Сегмент начинается с задержки из свойств устройства: PressPreSilence перед нажатием,
// HoldPreSilence перед первым сегментом удержания, и никакой задержки перед сегментом
// повтора (docs/harmony_pk/ssir-sequences.md).
TEST(ModelMigrationIr, SegmentsBeginWithTheLeadInSilenceFromDeviceProperties) {
    harmony::SourceCommand command;
    command.name = "VolumeUp";
    command.signal = harmony::ir::IrSignal{38000, {9000, -4500, 1000, -1000}};
    command.protocol = "RC6";
    command.repeatAt = 2;
    command.pressPreSilenceMs = 20;   // 20000 мкс — одно слово паузы
    command.holdPreSilenceMs = 25;    // 25000 мкс — одно слово паузы

    const auto result = harmony::mapIrCommands(std::vector<harmony::SourceCommand>{command});
    ASSERT_EQ(result.size(), 1U);
    const auto words = harmony::formats::variantFromSignal(command.signal).words;
    const std::vector<std::uint16_t> endOfSegment = {0x0001, 0x0000};

    std::vector<std::uint16_t> pressExpected = {20000};
    pressExpected.insert(pressExpected.end(), words.begin(), words.begin() + 2);
    pressExpected.insert(pressExpected.end(), endOfSegment.begin(), endOfSegment.end());
    EXPECT_EQ(result[0].sequence.variants.front().words, pressExpected)
        << "задержка нажатия, кадр, признак конца";

    // Удержание: своя задержка, тот же кадр, затем сегмент повтора без задержки.
    std::vector<std::uint16_t> holdExpected = {25000};
    holdExpected.insert(holdExpected.end(), pressExpected.begin() + 1, pressExpected.end());
    holdExpected.insert(holdExpected.end(), words.begin() + 2, words.end());
    holdExpected.insert(holdExpected.end(), endOfSegment.begin(), endOfSegment.end());
    EXPECT_EQ(result[0].holdSequence.variants.front().words, holdExpected)
        << "задержка удержания, кадр, повтор без задержки";
    EXPECT_EQ(result[0].holdSequence.variants.front().repeatAt, std::optional<std::size_t>(1 + 2 + 2))
        << "точка повтора — первое слово сегмента повтора";
}

namespace {

/// Записи нажатия и удержания с двумя вариантами из исполняемой программы протокола.
harmony::SourceCommand reversibleRecording(std::string_view protocol, unsigned variants) {
    harmony::SourceCommand source;
    source.name = "Recorded";
    const auto native = harmony::ir::nativeCommand(protocol, 1, 5);
    if (!native) { ADD_FAILURE() << native.error().message; return source; }
    for (unsigned toggle = 0; toggle < variants; ++toggle) {
        const auto tap = harmony::ir::runCarrier(native->protocol, native->code, toggle, 0);
        const auto held = harmony::ir::runCarrier(native->protocol, native->code, toggle, 1);
        if (!tap || !held || held->stageDurations.empty()) {
            ADD_FAILURE() << "fixture protocol did not render";
            return source;
        }
        auto press = harmony::formats::sequenceFromSignal(tap->signal);
        auto hold = press;
        auto& words = hold.variants.front();
        words.repeatAt = words.words.size();
        const auto repeat = harmony::formats::sequenceFromSignal(
            {tap->signal.frequency, held->stageDurations.back()});
        words.words.insert(words.words.end(), repeat.variants.front().words.begin(),
                           repeat.variants.front().words.end());
        if (!source.nativePress) {
            source.nativePress = press;
            source.nativeHold = hold;
        } else {
            source.nativePress->variants.push_back(press.variants.front());
            source.nativeHold->variants.push_back(hold.variants.front());
        }
    }
    return source;
}

} // namespace

TEST(ModelMigrationIr, ReverseChecksCompletePressHoldAndToggle) {
    for (const auto& protocol : {"NEC", "RC5"}) {
        const auto source = reversibleRecording(protocol, std::string_view(protocol) == "RC5" ? 2 : 1);
        const auto converted = harmony::protocolFromSequences(source);
        ASSERT_TRUE(converted) << protocol << ": " << converted.error().message;
        const auto tap = harmony::ir::runCarrier(converted->protocol, converted->code, 0, 0);
        ASSERT_TRUE(tap);
        EXPECT_EQ(tap->signal.durations,
            harmony::formats::firstFrameSignal(*source.nativePress)->durations);
    }
}

TEST(ModelMigrationIr, ReverseRefusesChangedRepeatAndMissingToggleVariant) {
    auto nec = reversibleRecording("NEC", 1);
    ASSERT_TRUE(nec.nativeHold);
    auto& variant = nec.nativeHold->variants.front();
    ASSERT_TRUE(variant.repeatAt);
    variant.words[*variant.repeatAt] = 0x8000 | 1234;
    EXPECT_FALSE(harmony::protocolFromSequences(nec));
    auto rc5 = reversibleRecording("RC5", 2);
    rc5.nativePress->variants.resize(1);
    rc5.nativeHold->variants.resize(1);
    EXPECT_FALSE(harmony::protocolFromSequences(rc5));
}

TEST(ModelMigrationIr, ReverseRefusesCarrierAndDelayChanges) {
    auto source = reversibleRecording("NEC", 1);
    ASSERT_TRUE(source.nativePress);
    source.nativePress->carrierOnNs = 0;
    EXPECT_FALSE(harmony::protocolFromSequences(source));
    source = reversibleRecording("NEC", 1);
    source.nativePress->variants.front().words.insert(
        source.nativePress->variants.front().words.begin(), 1000);
    EXPECT_FALSE(harmony::protocolFromSequences(source));
}
