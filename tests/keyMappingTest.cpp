/**
 * @file keyMappingTest.cpp
 * @brief X4: перенос имён кнопок при смене модели. Тест утверждает решения программы:
 *        что остаётся физической клавишей, что становится экранной кнопкой с тем же
 *        именем, как имя возвращается на физическую клавишу и когда программа отказывает.
 *        Ожидания — поведение после X4 (правило 9, п. 2: этап А).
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

} // namespace

// Клавиша, которая у целевой модели есть, остаёт физической: имя не переезжает на экран.
TEST(KeyMapping, PhysicalKeyStaysPhysical) {
    const auto target = model({key("VolumeUp")}, true);
    const auto plan = harmony::planKeyMapping(target, {"VolumeUp"}, {});
    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "VolumeUp");
    EXPECT_TRUE(plan[0].physical);
    EXPECT_EQ(plan[0].position, -1);
    EXPECT_TRUE(plan[0].refusal.empty());
}

// Клавиши у целевой модели нет — кнопка становится экранной с тем же именем,
// чтобы при возврате её можно было вернуть на физическую клавишу.
TEST(KeyMapping, MissingModelKeyBecomesScreenButtonWithSameName) {
    const auto target = model({key("VolumeUp")}, true);
    const std::vector<ScreenCell> cells{{"DVR", 5}};
    const auto plan = harmony::planKeyMapping(target, {"DVR"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "DVR");
    EXPECT_FALSE(plan[0].physical);
    EXPECT_EQ(plan[0].position, 5);
    EXPECT_TRUE(plan[0].refusal.empty());
}

// Возврат: то же имя на модели, где клавиша есть, снова становится физической.
// Имя проверяется по канону словаря, алиас «Dvr» — то же имя, что «DVR».
TEST(KeyMapping, ScreenButtonNameReturnsToPhysicalKey) {
    const auto back = model({key("DVR")}, true);
    const auto plan = harmony::planKeyMapping(back, {"Dvr"}, {});

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_EQ(plan[0].name, "DVR") << "имя сохраняется канонным словаря";
    EXPECT_TRUE(plan[0].physical);
}

// Экран не резиновый: мест нет — программа отказывает с причиной и не выдумывает позицию.
TEST(KeyMapping, RefusesWhenScreenHasNoFreeCell) {
    const auto target = model({key("VolumeUp")}, true);
    const auto plan = harmony::planKeyMapping(target, {"DVR"}, {});

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_FALSE(plan[0].physical);
    EXPECT_EQ(plan[0].position, -1);
    EXPECT_NE(plan[0].refusal.find("screen"), std::string::npos)
        << "в отказе названо, что именно кончилось";
}

// Имени нет в словаре — программа не придумывает кнопочное имя, а отказывает.
TEST(KeyMapping, RefusesNameWithoutDictionarySource) {
    const auto target = model({key("VolumeUp")}, true);
    const std::vector<ScreenCell> cells{{"", 2}};
    const auto plan = harmony::planKeyMapping(target, {"Teletext1"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_NE(plan[0].refusal.find("dictionary"), std::string::npos)
        << "в отказе названа причина: имени нет в словаре";
}

// Неполный список ничего не утверждает: программа не решает, что клавиши нет,
// но безопасное место для кнопки — экран, имя сохраняется для возврата.
TEST(KeyMapping, IncompleteListPlacesOnScreenWithoutClaimingKeyMissing) {
    const auto target = model({key("VolumeUp")}, false);
    const std::vector<ScreenCell> cells{{"", 7}};
    const auto plan = harmony::planKeyMapping(target, {"DVR"}, cells);

    ASSERT_EQ(plan.size(), 1U);
    EXPECT_FALSE(plan[0].physical);
    EXPECT_EQ(plan[0].position, 7);
    EXPECT_TRUE(plan[0].refusal.empty());
    EXPECT_EQ(plan[0].name, "DVR");
}
