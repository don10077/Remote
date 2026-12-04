#pragma once

/**
 * @file modelMigration.h
 * @brief X4: перенос пользовательских данных конфигурации на целевую модель.
 *
 * Функция собирает целевую конфигурацию из данных источника: устройства, команды,
 * активности, роли, входы и кнопки. Числа источника не становятся числами цели —
 * ссылки на последовательности даёт X2, здесь они только переносятся.
 *
 * Отчёт говорит о каждом элементе: что перенесено, что преобразовано и что нельзя
 * перенести. Ничего не убирается молча (решение владельца 26.11); файл с потерями не
 * получает статус готового к записи.
 */

#include "harmony/core/keyMapping.h"
#include "harmony/core/modelInfo.h"
#include "harmony/core/modelKeys.h"
#include "harmony/core/modelMigrationIr.h"
#include "harmony/core/model/remoteConfig.h"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace harmony {

/// О чём сообщает отчёт.
enum class MigrationKind {
    Device,   ///< устройство
    Activity, ///< активность
    Command,  ///< команда устройства
    Button,   ///< кнопка (физическая или экранная)
    Icon,     ///< значок кнопки
};

/// Что с элементом произошло.
enum class MigrationOutcome {
    Carried,   ///< перенесено как есть
    Converted, ///< у цели другое представление — названо, что изменилось
    Reported,  ///< перенести нельзя — причина названа
};

/// Одна запись отчёта.
struct MigrationItem {
    MigrationKind kind = MigrationKind::Device;
    std::string name;                     ///< имя элемента в источнике
    MigrationOutcome outcome = MigrationOutcome::Carried;
    std::string reason;                   ///< что изменилось или почему не перенесено
    bool blocks = false;                  ///< true — данные не перенесены, файл не готов к записи
};

/// Сводка переноса: что перенесено, что преобразовано, что требует решения.
struct MigrationReport {
    std::vector<MigrationItem> items;

    /// Запись отчёта об элементе с таким именем; nullptr — элемента нет.
    [[nodiscard]] const MigrationItem* find(std::string_view name, MigrationKind kind) const;
    /// Добавляет запись отчёта. Нужна службе переноса (X5), которая сообщает о фактах
    /// читателя; сама функция переноса (X4) такие записи не придумывает.
    void add(MigrationKind kind, const std::string& name, MigrationOutcome outcome,
            std::string reason, bool blocks = false);
    [[nodiscard]] std::vector<MigrationItem> reported() const;
    [[nodiscard]] std::vector<MigrationItem> converted() const;
    /// Файл не готов к записи: что-то из данных источника не перенесено.
    [[nodiscard]] bool blocksExport() const;
};

/// Команды одного устройства после X2 — с ссылками на последовательности цели.
struct MigratedDeviceCommands {
    std::string deviceId;                 ///< id устройства в источнике
    std::vector<MigratedCommand> commands;///< результаты X2 в порядке источника
};

/// Перенесённая конфигурация и отчёт по ней.
struct MigratedModel {
    model::RemoteConfig target;
    MigrationReport report;
};

/**
 * @brief Переносит конфигурацию на целевую модель.
 * @param source Конфигурация источника; не изменяется.
 * @param targetModel Целевая модель (нужна списку значков семейства).
 * @param targetKeys Назначаемые клавиши цели (`modelKeys()`).
 * @param deviceCells Ячейки экрана цели для кнопок устройств.
 * @param activityCells Ячейки экрана цели для кнопок активностей.
 * @param commands Результаты X2 по устройствам, в порядке источника.
 */
[[nodiscard]] MigratedModel migrateModel(const model::RemoteConfig& source,
                                         const ModelInfo& targetModel, const ModelKeys& targetKeys,
                                         std::span<const ScreenCell> deviceCells,
                                         std::span<const ScreenCell> activityCells,
                                         std::span<const MigratedDeviceCommands> commands);

/**
 * @brief Пишет XML перенесённой конфигурации в форме целевого семейства.
 *
 * Физическая клавиша пишется именем без позиции, экранная кнопка — подписью и позицией
 * ячейки. Команда получает <Data> так, как её хранит семейство: Protocol Code — номер и
 * код, Device Sequence — <ControllerId> и ссылки <Press>/<Hold>. Команда без перенесённой
 * последовательности <Data> не получает: её показывает отчёт.
 *
 * Модель хранит не всё, что есть в файле пульта: <User>, <Controller> и <ControllerId>
 * устройства сюда не входят — их пишет основа (X3). Свойства устройств и активностей,
 * состояния, задержки и действия переходов состояний — поля модели, и этот писатель их
 * пишет, потому что поля добавлены по данным файлов (27.11).
 */
[[nodiscard]] std::string migratedModelXml(const MigratedModel& migrated,
                                           const ModelInfo& targetModel);

} // namespace harmony
