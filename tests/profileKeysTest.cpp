/**
 * @file profileKeysTest.cpp
 * @brief Имена профиля как текст: зоны вида `Key` и поля `key` ячеек экранов.
 *
 * Тесты написаны до кода и были красными: `harmony/core/profileKeys.h` не существовал.
 * Порядок — тот, что отвечает `modelKeys()` (K4, A1): зоны в порядке файла, затем ячейки
 * экранов (фиксированная таблица ролей, ячейки по файлу). Фикстуры синтетические
 * (правило 19);
 * чтение встроенного профиля проверяется файлом, который лежит в git, и числа теста
 * названы по этому файлу.
 */

#include "harmony/core/profileKeys.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using harmony::ErrorCode;
using harmony::ProfileNames;
using harmony::Result;

std::string readText(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

// Порядок списка: зоны в порядке файла, экраны по фиксированной таблице ролей,
// ячейки по файлу.
TEST(ProfileKeys, ZonesInFileOrderAndScreensInFixedRoleOrder) {
    const auto names = harmony::profileNames(R"({"hardware":{"zones":[
        {"id":"VolumeUp","kind":"Key"},{"id":"Off","kind":"System"},
        {"id":"Select","kind":"Key"}]},"screens":[
        {"id":"keypad","role":"keypad","cells":[{"key":"Number1"}]},
        {"id":"transport","role":"transport","cells":[{"key":"Play"}]},
        {"id":"command","role":"command","cells":[{"key":"DVR"}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    EXPECT_EQ(names->zones, (std::vector<std::string>{"VolumeUp", "Select"}))
        << "зона вида System в список клавиш не входит, порядок — порядок файла";
    EXPECT_EQ(names->screenKeys,
              (std::vector<std::string>{"DVR", "Play", "Number1"}))
        << "фиксированная таблица ролей: command, transport, keypad";
}

// Ячейки профиля хранят экран и место. Для command slot место — порядок command slots,
// для фиксированных ячеек — порядок фиксированных ячеек внутри экрана.
TEST(ProfileKeys, CellsKeepScreenAndPlace) {
    const auto names = harmony::profileNames(R"({"screens":[
        {"role":"keypad","cells":[{"key":"Number1","kind":"ScreenKey"}]},
        {"role":"command","cells":[
            {"key":"Menu","kind":"ScreenSide"},
            {"key":"DVR","kind":"ScreenSlot"},
            {"kind":"ScreenSlot"}]},
        {"role":"transport","cells":[{"key":"Play","kind":"ScreenKey"}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    ASSERT_EQ(names->cells.size(), 5U)
        << "command: fixed Menu, command slot DVR, empty command slot; fixed screens";

    EXPECT_EQ(names->cells[0].screen, "command");
    EXPECT_EQ(names->cells[0].key, "Menu");
    EXPECT_EQ(names->cells[0].position, 0);
    EXPECT_TRUE(names->cells[0].fixed);

    EXPECT_EQ(names->cells[1].screen, "command");
    EXPECT_EQ(names->cells[1].key, "DVR");
    EXPECT_EQ(names->cells[1].position, 0);
    EXPECT_FALSE(names->cells[1].fixed);

    EXPECT_EQ(names->cells[2].screen, "command");
    EXPECT_EQ(names->cells[2].key, "");
    EXPECT_EQ(names->cells[2].position, 1);
    EXPECT_FALSE(names->cells[2].fixed);

    EXPECT_EQ(names->cells[3].screen, "transport");
    EXPECT_EQ(names->cells[3].key, "Play");
    EXPECT_EQ(names->cells[3].position, 0);
    EXPECT_TRUE(names->cells[3].fixed);

    EXPECT_EQ(names->cells[4].screen, "keypad");
    EXPECT_EQ(names->cells[4].key, "Number1");
    EXPECT_EQ(names->cells[4].position, 0);
    EXPECT_TRUE(names->cells[4].fixed);
}

// Клетка `ScreenSide` с полем `button` — физическая клавиша корпуса: config Logitech для 1100
// (skin 63) пишет кнопки на таких клетках именами клавиш. Ядро читает `button`, иначе список
// клавиш модели отвечает на вопрос «можно ли назначить» без боковых клавиш.
TEST(ProfileKeys, SideCellNamesItsPhysicalKey) {
    const auto names = harmony::profileNames(R"({"screens":[
        {"role":"command","cells":[
            {"id":"Left1","kind":"ScreenSide","button":"SoftLeft1"},
            {"id":"Right1","kind":"ScreenSide","key":"Menu","button":"SoftRight1"},
            {"id":"Slot1","kind":"ScreenSlot"}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    ASSERT_EQ(names->cells.size(), 3U);
    EXPECT_EQ(names->cells[0].physicalKey, "SoftLeft1");
    EXPECT_TRUE(names->cells[0].fixed);
    EXPECT_EQ(names->cells[1].key, "Menu");
    EXPECT_EQ(names->cells[1].physicalKey, "SoftRight1");
    EXPECT_EQ(names->cells[2].physicalKey, "") << "command slot — рисуемая клетка, клавиши нет";

    // `key` — назначение клетки, `button` — её клавиша: в списке оба имени, порядок по файлу.
    EXPECT_EQ(names->screenKeys, (std::vector<std::string>{"SoftLeft1", "Menu", "SoftRight1"}));
}

// Панель и подпись экрана — не клетка: на них нельзя назначить команду, поэтому места сетки
// у них нет, и кнопка без имени не сдвигается из-за панели.
TEST(ProfileKeys, PanelsAndLabelsHaveNoPlace) {
    const auto names = harmony::profileNames(R"({"screens":[
        {"role":"command","cells":[
            {"id":"BandTop","kind":"ScreenPanel","role":"band"},
            {"id":"Clock","kind":"ScreenLabel"},
            {"id":"Left1","kind":"ScreenSide","button":"SoftLeft1"},
            {"id":"Slot1","kind":"ScreenSlot"}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    ASSERT_EQ(names->cells.size(), 4U);
    EXPECT_EQ(names->cells[0].position, -1) << "панель места не тратит";
    EXPECT_EQ(names->cells[1].position, -1) << "подпись экрана места не тратит";
    EXPECT_EQ(names->cells[2].position, 0);
    EXPECT_EQ(names->cells[3].position, 0);
}

// Если в файле есть отдельное `position`, читатель использует его, а не порядок файла.
// Без `position` место остаётся порядком группы внутри экрана.
TEST(ProfileKeys, ExplicitPositionWinsWhenPresent) {
    const auto names = harmony::profileNames(R"({"screens":[
        {"role":"command","cells":[
            {"key":"DVR","kind":"ScreenSlot","position":5},
            {"key":"Info","kind":"ScreenSlot"}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    ASSERT_EQ(names->cells.size(), 2U);
    EXPECT_EQ(names->cells[0].screen, "command");
    EXPECT_EQ(names->cells[0].key, "DVR");
    EXPECT_EQ(names->cells[0].position, 5);
    EXPECT_FALSE(names->cells[0].fixed)
        << "ScreenSlot остаётся command slot, даже когда position задан";

    EXPECT_EQ(names->cells[1].screen, "command");
    EXPECT_EQ(names->cells[1].key, "Info");
    EXPECT_EQ(names->cells[1].position, 1);
    EXPECT_FALSE(names->cells[1].fixed);
}

// `fixed` задаёт флаг ячейки: значение из файла важнее вывода из `kind`. Группа порядка
// остаётся по `kind`, поэтому место без явного `position` — порядок своей группы.
TEST(ProfileKeys, ExplicitFixedWinsOverKindAndOrderStaysByKind) {
    const auto names = harmony::profileNames(R"({"screens":[
        {"role":"command","cells":[
            {"key":"Info","kind":"ScreenSlot","fixed":true},
            {"key":"DVR","kind":"ScreenSlot"},
            {"key":"Menu","kind":"ScreenSide","fixed":false}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    ASSERT_EQ(names->cells.size(), 3U);
    EXPECT_TRUE(names->cells[0].fixed) << "значение из файла важнее вывода из kind";
    EXPECT_EQ(names->cells[0].position, 0);

    EXPECT_FALSE(names->cells[1].fixed);
    EXPECT_EQ(names->cells[1].position, 1) << "порядок command slots считается по своей группе";

    EXPECT_FALSE(names->cells[2].fixed)
        << "явное fixed:false снимает фиксированность, выведенную из kind";
    EXPECT_EQ(names->cells[2].position, 0)
        << "порядок группы считается по kind, а не по fixed";
}

// Пустое имя программа не придумывает: зона без id и ячейка без `key` в список не входят.
TEST(ProfileKeys, EmptyNamesGiveNothing) {
    const auto names = harmony::profileNames(R"({"hardware":{"zones":[
        {"id":"","kind":"Key"},{"kind":"Key"},{"id":"Power","kind":"Key"}]},
        "screens":[{"id":"devices","role":"devices","cells":[{"key":""},{"key":"Play"},
        {"rect":[1,2,3,4]}]}]})");
    ASSERT_TRUE(names) << names.error().message;

    EXPECT_EQ(names->zones, (std::vector<std::string>{"Power"}));
    EXPECT_EQ(names->screenKeys, (std::vector<std::string>{"Play"}));
}

// Текст, который не является профилем, — отказ с причиной, а не пустой список: пустой
// список вызывающий прочитал бы как «у модели клавиш нет». Экран может быть только из
// фиксированной таблицы ролей; `options` в неё не входит.
TEST(ProfileKeys, RefusesTextThatIsNotAProfileOrScreenRole) {
    const auto broken = harmony::profileNames("not json");
    ASSERT_FALSE(broken);
    EXPECT_EQ(broken.error().code, ErrorCode::Format);
    EXPECT_EQ(broken.error().message, "the profile text is not JSON")
        << "причина называет, что именно не подходит";

    const auto array = harmony::profileNames("[]");
    ASSERT_FALSE(array);
    EXPECT_EQ(array.error().code, ErrorCode::Format);
    EXPECT_EQ(array.error().message, "the profile text is not a profile object")
        << "JSON есть, но это не объект профиля";

    const auto role = harmony::profileNames(R"({"screens":[{"role":"options",
        "cells":[{"key":"Play"}]}]})");
    ASSERT_FALSE(role);
    EXPECT_EQ(role.error().code, ErrorCode::Format);
    EXPECT_EQ(role.error().message, "the profile screen role “options” is outside the table")
        << "роль экрана вне фиксированной таблицы ролей";
}

// Встроенный профиль 1100 (файл `app/resources/remotes/1100/profile.json`): экран
// мультимедиа — роль `transport`, экран цифр — роль `keypad`. Фиксированная таблица
// ставит `transport` раньше `keypad`, поэтому имена экрана мультимедиа идут раньше цифр.
// Числа теста — из этого файла. Профиль называет и физические клавиши клеток (`button`):
// восемь боковых клавиш в каждом из четырёх экранов, поэтому их имена в списке раньше
// имён `key` того же экрана — порядок задаёт файл, а не вид клетки.
TEST(ProfileKeys, BuiltInProfile1100UsesTransportRoleBeforeKeypadRole) {
    const std::filesystem::path file = std::filesystem::path(HARMONY_SOURCE_DIR) / "app" /
                                       "resources" / "remotes" / "1100" / "profile.json";
    const auto names = harmony::profileNames(readText(file));
    ASSERT_TRUE(names) << names.error().message;

    EXPECT_EQ(names->zones.size(), 11U) << "в файле 11 зон вида Key";
    EXPECT_EQ(names->zones.front(), "VolumeUp");

    ASSERT_EQ(names->screenKeys.size(), 57U)
        << "32 боковых клавиш по полю `button` (4 экрана по 8), 13 ячеек экрана мультимедиа "
        << "и 12 ячеек экрана цифр в файле";
    EXPECT_EQ(names->screenKeys.front(), "SoftLeft1")
        << "первая названная клетка — боковая клавиша экрана избранного";
    EXPECT_EQ(names->screenKeys[16], "SoftLeft1") << "секция transport начинается с боковых клавиш";
    EXPECT_EQ(names->screenKeys[20], "Menu");
    EXPECT_EQ(names->screenKeys[35], "Slow");
    EXPECT_EQ(names->screenKeys[36], "Stop");
    EXPECT_EQ(names->screenKeys[45], "Number1")
        << "фиксированная таблица: роль transport раньше роли keypad";
    EXPECT_EQ(names->screenKeys.back(), "NumberHash");
}
