#pragma once

/** @file arch14Build.h
 * @brief Низкоуровневая сборка GSPM для 600/650/665/700.
 * Сборка рамки не означает готовность конфигурации к записи: сценарии, экраны и
 * служебные секции обязан предоставить компилятор проекта. Старый образ не подмешивается.
 */
#include "harmony/core/formats/irTables.h"
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace harmony::formats {

inline constexpr std::uint32_t kArch14Base = 0x030000;

/// Ссылка на байт именованного блока; адрес вычисляется только после размещения.
struct Arch14Reference {
    std::string block;
    std::size_t offset = 0;
};

/// Поле u24 little endian внутри блока, заменяемое абсолютным адресом.
struct Arch14Fixup {
    std::size_t offset = 0;
    Arch14Reference target;
};

/// Блок с явными ссылками. Произвольные байты, похожие на адреса, не исправляются.
struct Arch14Block {
    std::string name;
    Bytes bytes;
    std::vector<Arch14Fixup> fixups;
    bool keepInWindow = true; ///< Не пересекать границу 64 КиБ.
};

/// Вход компоновщика; prefix — данные между LWJL и первым размещаемым блоком.
struct Arch14Layout {
    Bytes prefix;
    std::vector<Arch14Block> blocks;
    std::array<std::optional<Arch14Reference>, 18> sections;
    std::size_t capacity = 0; ///< Обязательный предел размера, полученный из профиля/дампа.
};

/** @brief Размещает блоки, разрешает ссылки и записывает рамку с XOR16.
 * @param layout Полностью сформированные блоки; вход не меняется.
 * @return Образ либо ошибка отсутствующей/перекрывающейся ссылки, переполнения или рамки.
 * Не проверяет исполняемую семантику секций и не разрешает аппаратную запись.
 */
[[nodiscard]] Result<Bytes> buildArch14Image(const Arch14Layout& layout);

/// Нативные слова длительностей (бит 15 — импульс); отсутствие фазы отличается от наличия.
struct Arch14IrVariant {
    std::vector<std::uint16_t> press;
    std::optional<std::vector<std::uint16_t>> hold;
    std::optional<std::vector<std::uint16_t>> release;
};

/// Команда без адресов: точные параметры несущей и обе toggle-фазы сохраняются.
struct Arch14IrCommand {
    std::array<std::uint8_t, 5> prefix{1, 0, 0, 0, 0};
    std::uint32_t periodNs = 0;
    std::uint32_t halfPeriodNs = 0;
    std::vector<Arch14IrVariant> variants;
};

/** @brief Создаёт запись команды и блоки всех фаз в несжатом кодировании 1.
 * @param name Уникальный префикс имён. Таблица команд ссылается на name + ":record", байт 11.
 * @param command Одна или две фазы toggle; пустое нажатие запрещено.
 * @return Блоки со ссылками, ещё не размещённые в образе.
 */
[[nodiscard]] Result<std::vector<Arch14Block>> buildArch14Command(
    const std::string& name, const Arch14IrCommand& command);

/** @brief Читает команды секции 5 arch 14 с точными несущими и всеми фазами.
 * Кодирования 1 и 5 распаковываются в слова; неизвестное кодирование — ошибка.
 * @param payload Полный образ с проверяемой рамкой и суммой.
 * @return Устройства и их команды в порядке нативных индексов.
 */
[[nodiscard]] Result<std::vector<std::vector<Arch14IrCommand>>> readArch14Commands(
    std::span<const std::uint8_t> payload);

/** @brief Создаёт секции 4/5, общие индексы устройств и команды с сохранением порядка.
 * @param name Префикс: секция 4 — name + ":flat", секция 5 — name + ":devices".
 * @param devices Команды по устройствам; идентификаторы команд остаются (device << 8) | command.
 * @param firstStatusScreen Номер первого из 30 служебных экранов в скомпилированной конфигурации.
 */
[[nodiscard]] Result<std::vector<Arch14Block>> buildArch14Commands(
    const std::string& name, const std::vector<std::vector<Arch14IrCommand>>& devices,
    std::uint32_t firstStatusScreen);

/// Нативная инструкция: семантика условных операций не разворачивается в список отправок.
struct Arch14Atom {
    std::uint16_t operand = 0;
    std::uint8_t opcode = 0;
    bool operator==(const Arch14Atom&) const = default;
};

/// Назначение клавиши в контексте; flags есть только в длинной форме.
struct Arch14Key {
    std::optional<std::uint8_t> flags;
    std::uint8_t scan = 0;
    Arch14Atom action;
    bool operator==(const Arch14Key&) const = default;
};

/// Контекст сохраняет форму даже при пустом списке клавиш.
struct Arch14Context {
    bool longForm = false;
    std::vector<Arch14Key> keys;
    bool operator==(const Arch14Context&) const = default;
};

/// Переход переменной состояния: from/to включают специальные значения прошивки.
struct Arch14Transition {
    std::uint8_t flags = 0;
    std::uint16_t from = 0;
    std::uint16_t to = 0;
    Arch14Atom action;
    bool operator==(const Arch14Transition&) const = default;
};

/// Значение состояния с нативным порядком переходов.
struct Arch14State {
    std::uint16_t initial = 0;
    std::uint16_t limit = 0;
    std::uint8_t padding = 0;
    std::vector<Arch14Transition> transitions;
    bool operator==(const Arch14State&) const = default;
};

/// Исполняемые таблицы arch 14. Это промежуточное представление, а не полная конфигурация.
struct Arch14Runtime {
    std::vector<Arch14Context> contexts;              ///< сырой слот 9
    std::vector<std::vector<Arch14Atom>> objects;      ///< сырой слот 10
    std::array<std::uint16_t, 3> stateHeader{};         ///< narrow/wide/firstWide без пересчёта
    std::vector<Arch14State> states;                   ///< сырой слот 13
    bool operator==(const Arch14Runtime&) const = default;
};

/** @brief Читает таблицы действий, контекстов и переходов без потери условных инструкций.
 * @param payload Полный проверяемый образ arch 14; все три таблицы обязательны.
 * @return Таблицы в исходном порядке, включая неизвестные opcodes как непрозрачные атомы.
 */
[[nodiscard]] Result<Arch14Runtime> readArch14Runtime(std::span<const std::uint8_t> payload);

/** @brief Собирает нативные таблицы действий без изменения числовых ID.
 * @param name Префикс имён; корни секций: :contexts, :objects, :states.
 * @param runtime Проверенное представление; вызвавший отвечает за смысл ссылок и инструкций.
 * @return Блоки для компоновщика; сами по себе не разрешают запись в пульт.
 */
[[nodiscard]] Result<std::vector<Arch14Block>> buildArch14Runtime(
    const std::string& name, const Arch14Runtime& runtime);

/// Запись списка тегов: тег — код события клавиши либо обработчик режима или набора.
struct Arch14TaggedEntry {
    std::optional<std::uint8_t> flags; ///< есть только в длинной форме
    std::uint8_t tag = 0;
    Arch14Atom action;
    bool operator==(const Arch14TaggedEntry&) const = default;
};

/// Список тегов в одной из двух форм; пустой список всегда длинный.
struct Arch14TaggedList {
    bool longForm = false;
    std::vector<Arch14TaggedEntry> entries;
    bool operator==(const Arch14TaggedList&) const = default;
};

/// Ветвь переключателя по значению переменной состояния.
struct Arch14SwitchCase {
    std::uint16_t value = 0;
    std::size_t program = 0; ///< индекс программы в общем пуле
    bool operator==(const Arch14SwitchCase&) const = default;
};

/// Ветвь переключателя по диапазону значений.
struct Arch14SwitchRange {
    std::uint16_t low = 0;
    std::uint16_t high = 0;
    std::size_t program = 0;
    bool operator==(const Arch14SwitchRange&) const = default;
};

/// Ссылка на inline-строку: программа и номер инструкции с opcode 5.
struct Arch14TextRef {
    std::size_t program = 0;
    std::size_t instruction = 0;
    bool operator==(const Arch14TextRef&) const = default;
};

/** @brief Инструкция языка экранов; поля имеют смысл только для своего opcode.
 * Поддержаны opcodes 0, 1, 2, 3, 4, 5, 16, 17, 18, 19 и 20. Неизвестный opcode
 * не угадывается: чтение и сборка возвращают ошибку.
 */
struct Arch14ScreenInstruction {
    std::uint8_t opcode = 0;
    /// Сырые байты позиции: x,y у opcodes 2, 4 и 5; x,y,width,height у opcode 1;
    /// dx,dy,sx,sy,width,height у opcode 3.
    std::array<std::uint8_t, 6> position{};
    std::uint16_t color = 0;                 ///< opcode 1, старший байт первым
    std::uint8_t font = 0;                   ///< opcode 16
    Arch14Atom action;                       ///< opcode 17
    std::uint16_t state = 0;                 ///< opcode 18/19; на диске всегда один байт
    std::vector<Arch14SwitchCase> cases;     ///< opcode 18/19
    std::vector<Arch14SwitchRange> ranges;   ///< opcode 18/19
    std::vector<std::uint8_t> text;          ///< opcode 5, без завершающего нуля
    std::size_t picture = 0;                 ///< opcode 2/3, смещение от начала банка
    std::size_t program = 0;                 ///< opcode 20, индекс программы
    Arch14TextRef textRef;                   ///< opcode 4
    bool operator==(const Arch14ScreenInstruction&) const = default;
};

/// Программа рисования заканчивается opcode 0 или безусловным переходом 20.
struct Arch14ScreenProgram {
    std::vector<Arch14ScreenInstruction> instructions;
    bool operator==(const Arch14ScreenProgram&) const = default;
};

/// Страница режима: список тегов из слота 8 и программа перед записью страницы.
struct Arch14ModePage {
    Arch14TaggedList list;
    std::size_t program = 0;
    bool operator==(const Arch14ModePage&) const = default;
};

/// Режим: собственный список тегов, страницы и байт kind из дискриминатора.
struct Arch14Mode {
    std::uint8_t kind = 0;
    Arch14TaggedList list;
    std::vector<Arch14ModePage> pages;
    bool operator==(const Arch14Mode&) const = default;
};

/** @brief Сырые экранные таблицы arch 14: режимы, списки, программы и изображения.
 * Пул программ начинается корнями (программы страниц в порядке режимов, затем
 * таблица слота 11) и продолжается ветвями переключателей в порядке обнаружения.
 * Ссылки внутри инструкций хранят индексы пула, а не адреса.
 */
struct Arch14Screens {
    std::vector<Arch14Mode> modes;             ///< сырой слот 6
    std::vector<Arch14Atom> startup;           ///< ведущий список слота 8
    std::vector<Arch14ScreenProgram> programs; ///< общий пул программ
    std::vector<std::size_t> table;            ///< сырой слот 11, индексы программ
    Bytes pictures;                            ///< сырой слот 17; банк начинается с +2
    bool operator==(const Arch14Screens&) const = default;
};

/** @brief Читает режимы, списки страниц, программы рисования и банк изображений.
 * @param payload Полный проверяемый образ arch 14; слоты 6, 8, 11 и 17 обязательны.
 * @return Представление без адресов; неизвестный opcode или оборванная ссылка — ошибка.
 */
[[nodiscard]] Result<Arch14Screens> readArch14Screens(std::span<const std::uint8_t> payload);

/** @brief Собирает экранные таблицы, сохраняя порядок режимов, страниц и программ.
 * @param name Префикс имён; корни секций: :modes, :lists, :programs, :pictures.
 * @param screens Проверенное представление; пул программ должен идти в порядке обнаружения.
 * @return Блоки для компоновщика; сами по себе не разрешают запись в пульт.
 */
[[nodiscard]] Result<std::vector<Arch14Block>> buildArch14Screens(
    const std::string& name, const Arch14Screens& screens);

} // namespace harmony::formats
