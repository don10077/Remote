#pragma once

/**
 * @file screenRoles.h
 * @brief Фиксированная таблица экранов: шесть ролей и один порядок.
 *
 * Таблица одна для ядра и приложения. Роли вне неё не создаются; если файл содержит
 * роль вне таблицы, читатель отказывает с причиной, а программа не придумывает имя экрана.
 * `transport` и `keypad` — имена файлов; `display` — только подпись для показа.
 * Старые слова `media` и `numpad` в таблице отсутствуют.
 */

#include <array>
#include <string>
#include <string_view>

namespace harmony {

/// Ячейка экрана профиля: фиксированная роль, имя `key`, место и признак фиксированности.
struct ScreenCell {
    std::string screen;     ///< Фиксированная роль экрана
    std::string key;        ///< Поле `key`; пусто — имени нет
    int position = -1;      ///< Место внутри экрана
    bool fixed = false;     ///< true — фиксированная ячейка; command slot — false
    std::string physicalKey;///< Поле `button`: физическая клавиша этой клетки; пусто — рисуемая клетка
};

struct ScreenRole {
    std::string_view role;
};

inline constexpr std::array<ScreenRole, 6> kScreenRoleTable{{
    {"activity"},
    {"favorites"},
    {"devices"},
    {"command"},
    {"transport"},
    {"keypad"},
}};

inline const ScreenRole* screenRole(std::string_view role) {
    for (const auto& entry : kScreenRoleTable) {
        if (entry.role == role) {
            return &entry;
        }
    }
    return nullptr;
}

inline bool isScreenRole(std::string_view role) {
    return screenRole(role) != nullptr;
}

inline int screenRoleIndex(std::string_view role) {
    for (std::size_t i = 0; i < kScreenRoleTable.size(); ++i) {
        if (kScreenRoleTable[i].role == role) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace harmony
