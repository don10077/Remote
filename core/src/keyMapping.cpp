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

int firstFreePlace(const std::set<int>& used) {
    int position = 0;
    for (const int taken : used) {
        if (taken > position) break;
        if (taken == position) ++position;
    }
    return position;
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

        const auto* info = keyInfo(place.name);
        const std::string screen = info ? screenFromCategory(*info, defaultScreen) : defaultScreen;
        const auto matches = [&](const ScreenCell& cell) {
            return cell.position >= 0 && (cell.key == place.name || cell.physicalKey == place.name);
        };
        const ScreenCell* preferred = nullptr;
        for (const auto& cell : cells) {
            if (matches(cell)) {
                if (!preferred) preferred = &cell;
                if (cell.screen == screen) {
                    preferred = &cell;
                    break;
                }
            }
        }
        place.screen = preferred ? preferred->screen : defaultScreen;
        if (preferred) {
            place.fixed = preferred->fixed;
            place.physicalKey = preferred->physicalKey;
            std::set<int> taken;
            for (const auto& cell : cells) {
                if (!matches(cell) || cell.screen != place.screen || cell.fixed != place.fixed ||
                    taken.count(cell.position)) {
                    continue;
                }
                taken.insert(cell.position);
                place.positions.push_back(cell.position);
                // Место сетки тратит только command slot. Именованная фиксированная клетка
                // (боковая клавиша, клетка transport или keypad) пишется именем и без позиции,
                // поэтому для других кнопок она остаётся свободной.
                if (!cell.fixed) used[place.screen].insert(cell.position);
            }
        }

        out.push_back(place);
    }

    for (auto& place : out) {
        if (place.physical || !place.warning.empty() || !place.positions.empty()) continue;
        place.fixed = false;
        place.screen = defaultScreen;
        auto& positions = used[place.screen];
        const int position = firstFreePlace(positions);
        positions.insert(position);
        place.positions.push_back(position);
    }
    return out;
}

} // namespace harmony
