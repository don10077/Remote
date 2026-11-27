/**
 * @file keyMapping.cpp
 * @brief X4: решения размещения имён кнопок при смене модели.
 */

#include "harmony/core/keyMapping.h"

#include "harmony/core/keyVocabulary.h"
#include "harmony/core/screenRoles.h"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace harmony {

int firstFreePlace(const std::set<int>& used, int capacity) {
    if (capacity <= 0) {
        return -1;
    }
    int position = 0;
    while (position < capacity && used.count(position) != 0) {
        ++position;
    }
    return position < capacity ? position : -1;
}

int capacityForScreen(std::span<const ScreenCell> cells, const std::string& screen) {
    const bool fixedScreen = isFixedScreenRole(screen);
    int capacity = 0;
    for (const auto& cell : cells) {
        if (cell.screen != screen) {
            continue;
        }
        if ((fixedScreen && cell.fixed) || (!fixedScreen && !cell.fixed)) {
            ++capacity;
        }
    }
    return capacity;
}

namespace {

std::string screenFromCategory(const KeyNameInfo& info, const std::string& defaultScreen) {
    if (info.category == KeyCategory::Transport) {
        return "transport";
    }
    if (info.category == KeyCategory::Digit) {
        return "keypad";
    }
    return defaultScreen;
}

std::string noPlaceWarning(const std::string& screen, const std::string& name) {
    if (isFixedScreenRole(screen)) {
        return "the fixed screen “" + screen + "” has no place for “" + name + "”";
    }
    if (screen == "command") {
        return "the command screen has no place for “" + name + "”";
    }
    return "the screen “" + screen + "” has no place for “" + name + "”";
}

} // namespace

std::vector<KeyPlacement> planKeyMapping(const ModelKeys& target,
                                         const std::vector<std::string>& names,
                                         std::span<const ScreenCell> cells,
                                         std::string defaultScreen) {
    std::vector<KeyPlacement> out;
    std::map<std::string, std::set<int>> used;

    for (const auto& raw : names) {
        KeyPlacement place;

        // Имя берётся из словаря: имени нет — программа не придумывает его, а предупреждает.
        const auto canonical = canonicalKeyName(raw);
        if (!canonical) {
            place.name = raw;
            place.warning = "the name “" + raw + "” has no dictionary source";
            out.push_back(place);
            continue;
        }
        place.name = std::string(*canonical);

        // Имя есть у модели как физическая клавиша — оно остаётся физической.
        if (keyIsModelName(target, place.name)) {
            place.physical = true;
            out.push_back(place);
            continue;
        }

        // Именованная ячейка даёт все свои целевые места. Фиксированная ячейка не
        // превращается в одну выбранную точку.
        for (const auto& cell : cells) {
            if (cell.key == place.name && cell.position >= 0) {
                place.screen = cell.screen;
                place.fixed = cell.fixed;
                place.positions.push_back(cell.position);
                used[place.screen].insert(cell.position);
            }
        }
        if (!place.positions.empty()) {
            out.push_back(place);
            continue;
        }

        const auto* info = keyInfo(place.name);
        if (info == nullptr) {
            place.warning = "the name “" + place.name + "” has no dictionary source";
            out.push_back(place);
            continue;
        }

        const std::string screen = screenFromCategory(*info, defaultScreen);
        const int capacity = capacityForScreen(cells, screen);
        const int position = firstFreePlace(used[screen], capacity);
        if (position >= 0) {
            place.screen = screen;
            place.fixed = isFixedScreenRole(screen);
            place.positions.push_back(position);
            used[screen].insert(position);
        } else {
            place.warning = noPlaceWarning(screen, place.name);
        }

        out.push_back(place);
    }

    return out;
}

} // namespace harmony