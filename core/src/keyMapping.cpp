/**
 * @file keyMapping.cpp
 * @brief X4: решения размещения имён кнопок при смене модели.
 */

#include "harmony/core/keyMapping.h"

#include "harmony/core/keyVocabulary.h"

namespace harmony {

std::vector<KeyPlacement> planKeyMapping(const ModelKeys& target,
                                         const std::vector<std::string>& names,
                                         std::span<const ScreenCell> cells) {
    std::vector<KeyPlacement> out;
    std::vector<bool> used(cells.size(), false);

    for (const auto& raw : names) {
        KeyPlacement place;

        // Имя берётся из словаря: имени нет — программа не придумывает его, а отказывает.
        const auto canonical = canonicalKeyName(raw);
        if (!canonical) {
            place.name = raw;
            place.refusal = "the name “" + raw + "” has no dictionary source";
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

        // Имя не физическая клавиша модели: кнопка становится экранной с тем же именем.
        // Неполный список не утверждает, что клавиши нет, но экран есть у всех моделей,
        // и имя сохраняется для возврата на физическую клавишу.
        int cell = -1;
        for (std::size_t i = 0; i < cells.size(); ++i) {
            if (!used[i] && cells[i].key == place.name) {
                cell = static_cast<int>(i);
                break;
            }
        }
        if (cell < 0) {
            for (std::size_t i = 0; i < cells.size(); ++i) {
                if (!used[i]) {
                    cell = static_cast<int>(i);
                    break;
                }
            }
        }
        if (cell < 0) {
            place.refusal = "the screen has no free cell for “" + place.name + "”";
            out.push_back(place);
            continue;
        }
        used[cell] = true;
        place.position = cells[cell].position;
        out.push_back(place);
    }
    return out;
}

} // namespace harmony
