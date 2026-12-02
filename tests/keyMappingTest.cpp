/**
 * @file keyMappingTest.cpp
 * @brief X4: перенос имён кнопок при смене модели. Тест утверждает решения программы:
 *        что остаётся физической клавишей, что становится экранной кнопкой с тем же
 *        именем, как имя возвращается на физическую клавишу и когда программа отказывает.
 *        Ожидания — поведение после X4 (правило 9, п. 2: этап А).
 *
 * Фикстура синтетическая (правило 19): имена взяты из словаря, позиции условные.
 * Решение: места считаются внутри экрана. Для command вместимость — command slots.
 * Для keypad и transport — фиксированные ячейки. Фиксированное имя может иметь
 * несколько целевых мест, поэтому программа возвращает все места, а не одну точку.
 */

#include "harmony/core/keyMapping.h"
#include "harmony/core/modelKeys.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

using harmony::KeyPlacement;
using harmony::ModelKey;
using harmony::ModelKeys;
using harmony::ScreenCell;

namespace {

ModelKeys model(std::vector<ModelKey> keys, bool complete) {
    ModelKeys result;
    result.keys = std::move(keys);
    result.complete = complete;
    return result;
}

ModelKey key(const std::string& name) {
    return {name, std::nullopt, harmony::KeySource::Profile};
}

/// Имя из поля `key` или `button` ячейки экрана: назначаемая клавиша, не зона вида `Key`.
ModelKey screenKey(const std::string& name) {
    return {name, std::nullopt, harmony::KeySource::ProfileScreen};
}

ScreenCell cell(const std::string& screen, const std::string& key, int position, bool fixed,
                const std::string& physicalKey = {}) {
    return ScreenCell{screen, key, position, fixed, physicalKey};
}

std::vector<int> positions(const KeyPlacement& place) {
    return place.positions;
}

} // namespace

// Клавиша, которая у целевой модели есть, остаётся физической: имя не переезжает на экран.
TEST(KeyMapping, PhysicalKeyStaysPhysical) {
    const auto target = model({key("VolumeUp")}, true);
    const auto plan = harmony::planKeyMapping(target, {"VolumeUp"}, {});

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "VolumeUp");
    EXPECT_TRUE(plan[0].physical);
    EXPECT_TRUE(plan[0].screen.empty());
    EXPECT_TRUE(plan[0].positions.empty());
    EXPECT_TRUE(plan[0].warning.empty());
}

// Клавиши у целевой модели нет — кнопка становится экранной с тем же именем,
// чтобы при возврате её можно было вернуть на физическую клавишу.
TEST(KeyMapping, MissingModelKeyBecomesScreenButtonWithSameName) {
    const auto target = model({key("VolumeUp")}, true);
    const std::vector<ScreenCell> cells{cell("command", "DVR", 5, false)};
    const auto plan = harmony::planKeyMapping(target, {"DVR"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "DVR");
    EXPECT_FALSE(plan[0].physical);
    EXPECT_EQ(plan[0].screen, "command");
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{5}));
    EXPECT_TRUE(plan[0].warning.empty());
}

// Клетка `ScreenSide` с `button` — физическая клавиша корпуса, а не рисуемая клетка:
// решение хранит имя клавиши, иначе писатель потеряет её (замер config 1100, skin 63).
// Имя берётся по канону словаря: `SideBarRight2` — то же имя, что `SoftRight2`.
TEST(KeyMapping, SideCellKeepsThePhysicalKeyOfTheModel) {
    const auto target = model({screenKey("SoftRight2")}, true);
    const std::vector<ScreenCell> cells{cell("command", "", 1, true, "SoftRight2")};
    const auto plan = harmony::planKeyMapping(target, {"SideBarRight2"}, cells, "activity");

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "SoftRight2");
    EXPECT_FALSE(plan[0].physical) << "клетка экрана, а не зона вида `Key`";
    EXPECT_EQ(plan[0].screen, "command");
    EXPECT_EQ(plan[0].physicalKey, "SoftRight2");
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{1}));
    EXPECT_TRUE(plan[0].warning.empty());
}

// Возврат: то же имя на модели, где клавиша есть, снова становится физической.
// Имя проверяется по канону словаря, алиас «Dvr» — то же имя, что «DVR».
TEST(KeyMapping, ScreenButtonNameReturnsToPhysicalKey) {
    const auto back = model({key("DVR")}, true);
    const auto plan = harmony::planKeyMapping(back, {"Dvr"}, {});

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "DVR") << "имя сохраняется канонным словаря";
    EXPECT_TRUE(plan[0].physical);
    EXPECT_TRUE(plan[0].screen.empty());
    EXPECT_TRUE(plan[0].positions.empty());
}

// Места принадлежат экрану: имена с keypad, transport и command не конкурируют
// за одно место и получают своё место внутри экрана.
TEST(KeyMapping, PlacesArePerScreenNotSharedAcrossScreens) {
    const auto target = model({key("Off"), key("ChannelUp")}, true);
    const std::vector<ScreenCell> cells{
        cell("keypad", "Number1", 0, true),
        cell("transport", "Play", 0, true),
        cell("command", "DVR", 0, false),
    };
    const auto plan = harmony::planKeyMapping(target, {"Number1", "Play", "DVR"}, cells);

    ASSERT_EQ(plan.size(), 3U);
    EXPECT_EQ(plan[0].screen, "keypad") << "цифра остаётся на экране цифр";
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{0}));

    EXPECT_EQ(plan[1].screen, "transport") << "медиаклавиша остаётся на экране transport";
    EXPECT_EQ(positions(plan[1]), (std::vector<int>{0}));

    EXPECT_EQ(plan[2].screen, "command");
    EXPECT_EQ(positions(plan[2]), (std::vector<int>{0}));
}

// Для command вместимость — command slots. Фиксированная ячейка не является command slot
// и не тратит command capacity.
TEST(KeyMapping, FixedCellLeavesEarlierFreePositionsForOtherButtons) {
    const auto target = model({key("Off")}, true);
    const std::vector<ScreenCell> cells{
        cell("command", "Menu", 5, true),
        cell("command", "", 0, false),
        cell("command", "", 1, false),
    };
    const auto plan = harmony::planKeyMapping(target, {"Menu", "DVR", "Exit", "Info"}, cells);

    ASSERT_EQ(plan.size(), 4U);
    EXPECT_EQ(plan[0].screen, "command");
    EXPECT_TRUE(plan[0].fixed) << "именная фиксированная ячейка остаётся фиксированной";
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{5}));

    EXPECT_EQ(plan[1].screen, "command");
    EXPECT_FALSE(plan[1].fixed);
    EXPECT_EQ(positions(plan[1]), (std::vector<int>{0}));

    EXPECT_EQ(plan[2].screen, "command");
    EXPECT_FALSE(plan[2].fixed);
    EXPECT_EQ(positions(plan[2]), (std::vector<int>{1}));

    EXPECT_EQ(positions(plan[3]), (std::vector<int>{2}));
    EXPECT_TRUE(plan[3].warning.empty());
}

// Именованная фиксированная клетка пишется именем без позиции, поэтому место сетки она не
// тратит: кнопка без имени получает своё место, даже если клетка клавиши стоит в том же месте.
TEST(KeyMapping, NamedFixedCellDoesNotUseTheGridPlace) {
    const auto target = model({screenKey("SoftRight1")}, true);
    const std::vector<ScreenCell> cells{
        cell("command", "", 0, true, "SoftRight1"),
        cell("command", "", 0, false),
    };
    const auto plan = harmony::planKeyMapping(target, {"SoftRight1", "DVR"}, cells);

    ASSERT_EQ(plan.size(), 2U);
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{0}));

    EXPECT_EQ(plan[1].screen, "command");
    EXPECT_FALSE(plan[1].fixed);
    EXPECT_EQ(positions(plan[1]), (std::vector<int>{0}))
        << "кнопка без имени не сдвигается из-за именованной клетки";
}

// Фиксированное имя не выбирает одно место молча: если целевых фиксированных ячеек
// несколько, программа возвращает все целевые места.
TEST(KeyMapping, FixedNameCanHaveMultipleTargetPlaces) {
    const auto target = model({key("Off")}, true);
    const std::vector<ScreenCell> cells{
        cell("command", "Menu", 4, true),
        cell("command", "Menu", 7, true),
    };
    const auto plan = harmony::planKeyMapping(target, {"Menu"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].screen, "command");
    EXPECT_TRUE(plan[0].fixed);
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{4, 7}));
    EXPECT_TRUE(plan[0].warning.empty());
}

// Имена вне фиксированных экранов идут на command и получают свободный command slot.
TEST(KeyMapping, OtherNamesContinueBeyondTheFirstCommandPage) {
    const auto target = model({key("Off")}, true);
    const std::vector<ScreenCell> cells{
        cell("command", "", 0, false),
        cell("command", "", 1, false),
    };
    const auto plan = harmony::planKeyMapping(target, {"Menu", "Guide", "Info"}, cells);

    ASSERT_EQ(plan.size(), 3U);
    EXPECT_EQ(plan[0].screen, "command");
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{0}));

    EXPECT_EQ(plan[1].screen, "command");
    EXPECT_EQ(positions(plan[1]), (std::vector<int>{1}));

    EXPECT_EQ(positions(plan[2]), (std::vector<int>{2}));
    EXPECT_TRUE(plan[2].warning.empty());
}

// Цифры и клавиши мультимедии — имена словаря: у 1000 серии их нет как физических
// клавиш, поэтому кнопка получает место своей экранной ячейки.
TEST(KeyMapping, DigitsAndMediaKeysUseTheirFixedCells) {
    const auto target = model({key("Off"), key("ChannelUp")}, true);
    const std::vector<ScreenCell> cells{
        cell("keypad", "Number1", 0, true),
        cell("keypad", "Number2", 1, true),
        cell("transport", "Play", 0, true),
    };
    const auto plan = harmony::planKeyMapping(target, {"Number1", "Play"}, cells);

    ASSERT_EQ(plan.size(), 2U);
    EXPECT_FALSE(plan[0].physical) << "у целевого семейства клавиши цифр нет";
    EXPECT_EQ(plan[0].screen, "keypad");
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{0}));

    EXPECT_FALSE(plan[1].physical) << "у целевого семейства клавиши мультимедии нет";
    EXPECT_EQ(plan[1].screen, "transport");
    EXPECT_EQ(positions(plan[1]), (std::vector<int>{0}));
}

// Если у команды нет именованной ячейки, она попадает в обычный список.
TEST(KeyMapping, MissingFixedCellUsesThePagedScreen) {
    const auto target = model({key("Off")}, true);
    const std::vector<ScreenCell> cells{cell("keypad", "Number1", 0, true)};
    const auto plan = harmony::planKeyMapping(target, {"Number1", "Number2"}, cells);

    ASSERT_EQ(plan.size(), 2U);
    EXPECT_EQ(plan[0].screen, "keypad");
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{0}));

    EXPECT_EQ(plan[1].screen, "command");
    EXPECT_EQ(positions(plan[1]), (std::vector<int>{0}));
    EXPECT_TRUE(plan[1].warning.empty());
}

// Экран по умолчанию задаёт вызывающий: имя без категории словаря идёт на экран цели,
// а не всегда на command. Категория словаря для своих имён остаётся важнее.
TEST(KeyMapping, DefaultScreenIsTheCallerScreen) {
    const auto target = model({key("Off")}, true);
    const std::vector<ScreenCell> cells{
        cell("devices", "", 0, false),
        cell("transport", "", 0, true),
    };
    const auto plan = harmony::planKeyMapping(target, {"Info"}, cells, "devices");

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].screen, "devices") << "экран берётся от вызывающего, не из command";
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{0}));

    const auto byCategory = harmony::planKeyMapping(target, {"Play"}, cells, "devices");
    ASSERT_EQ(byCategory.size(), 1U);
    EXPECT_EQ(byCategory[0].screen, "devices")
        << "без именованного места медиаклавиша идёт на экран владельца";
}

// Имени нет в словаре — программа не придумывает кнопочное имя, а предупреждает.
TEST(KeyMapping, WarnsNameWithoutDictionarySource) {
    const auto target = model({key("VolumeUp")}, true);
    const std::vector<ScreenCell> cells{cell("command", "", 0, false)};
    const auto plan = harmony::planKeyMapping(target, {"Teletext1"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_TRUE(plan[0].positions.empty());
    EXPECT_EQ(plan[0].warning, "the name “Teletext1” has no dictionary source");
}

// Неполный список ничего не утверждает: программа не решает, что клавиши нет,
// но безопасное место для кнопки — экран command, имя сохраняется для возврата.
TEST(KeyMapping, IncompleteListPlacesOnCommandWithoutClaimingKeyMissing) {
    const auto target = model({key("VolumeUp")}, false);
    const std::vector<ScreenCell> cells{cell("command", "DVR", 7, false)};
    const auto plan = harmony::planKeyMapping(target, {"DVR"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_FALSE(plan[0].physical);
    EXPECT_EQ(plan[0].screen, "command");
    EXPECT_EQ(positions(plan[0]), (std::vector<int>{7}));
    EXPECT_TRUE(plan[0].warning.empty());
    EXPECT_EQ(plan[0].name, "DVR");
}
