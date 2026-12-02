/**
 * @file profileKeys.cpp
 * @brief Имена профиля из текста: зоны вида `Key` и поля `key` ячеек экранов.
 *
 * Тесты — `tests/profileKeysTest.cpp`.
 */

#include "harmony/core/profileKeys.h"
#include "harmony/core/screenRoles.h"

#include <nlohmann/json.hpp>

#include <array>
#include <string>

namespace harmony {

using Json = nlohmann::json;

Result<ProfileNames> profileNames(std::string_view jsonText) {
    const auto parsed = Json::parse(std::string(jsonText), nullptr, false);
    if (parsed.is_discarded()) {
        return makeError(ErrorCode::Format, "the profile text is not JSON");
    }
    if (!parsed.is_object()) {
        return makeError(ErrorCode::Format, "the profile text is not a profile object");
    }

    ProfileNames names;

    // Зоны вида `Key` в порядке файла; другие виды — не клавиши.
    const auto hardware = parsed.value("hardware", Json::object());
    if (hardware.is_object()) {
        const auto zones = hardware.value("zones", Json::array());
        if (zones.is_array()) {
            for (const auto& zone : zones) {
                if (!zone.is_object() || zone.value("kind", std::string()) != "Key") {
                    continue;
                }
                const auto id = zone.value("id", std::string());
                if (!id.empty()) {
                    names.zones.push_back(id);
                }
            }
        }
    }

    // Экраны по фиксированной таблице ролей, ячейки в порядке файла.
    const auto screens = parsed.value("screens", Json::array());
    if (!screens.is_array()) {
        return names;
    }

    std::array<Json, kScreenRoleTable.size()> byRole;
    for (const auto& screen : screens) {
        if (!screen.is_object()) {
            continue;
        }
        auto role = screen.value("role", std::string());
        if (role.empty()) {
            role = screen.value("id", std::string());
        }
        const int index = screenRoleIndex(role);
        if (index < 0) {
            return makeError(ErrorCode::Format,
                             "the profile screen role “%1” is outside the table", {role});
        }
        if (byRole[index].is_null()) {
            byRole[index] = screen;
        }
    }

    for (std::size_t roleIndex = 0; roleIndex < kScreenRoleTable.size(); ++roleIndex) {
        const auto& screen = byRole[roleIndex];
        if (!screen.is_object()) {
            continue;
        }

        int fixedOrder = 0;
        int slotOrder = 0;
        for (const auto& cell : screen.value("cells", Json::array())) {
            if (!cell.is_object()) {
                continue;
            }

            const auto kind = cell.value("kind", std::string());
            const auto key = cell.value("key", std::string());
            const auto button = cell.value("button", std::string());
            const bool commandSlot = kind == "ScreenSlot";
            const bool fixed = cell.value("fixed", !commandSlot);
            if (key.empty() && !commandSlot && !fixed) {
                continue;
            }

            // Панель и подпись экрана — не клетка: на неё нельзя назначить команду, поэтому
            // места сетки у неё нет. Config 1100 (skin 63) нумерует позиции по клеткам,
            // и боковая клавиша пишется именем без позиции.
            const bool placeable = kind != "ScreenPanel" && kind != "ScreenLabel";
            int position = -1;
            if (placeable) {
                position = commandSlot ? slotOrder++ : fixedOrder++;
                const auto explicitPosition = cell.find("position");
                if (explicitPosition != cell.end() && explicitPosition->is_number()) {
                    position = explicitPosition->get<int>();
                }
            }

            ScreenCell sc;
            sc.screen = std::string(kScreenRoleTable[roleIndex].role);
            sc.key = key;
            sc.physicalKey = button;
            sc.fixed = fixed;
            sc.position = position;
            names.cells.push_back(sc);

            // Имена клетки: `key` — имя словаря, `button` — физическая клавиша этой клетки.
            // Клетка `ScreenSide` с `button` нажимается клавишей на корпусе, поэтому её имя
            // входит в список клавиш модели наравне с `key`.
            if (!key.empty()) {
                names.screenKeys.push_back(key);
            }
            if (!button.empty() && button != key) {
                names.screenKeys.push_back(button);
            }
        }
    }

    return names;
}

} // namespace harmony
