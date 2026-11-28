#pragma once

/**
 * @file modelMigrationRun.h
 * @brief X5: одна служба ядра для переноса конфигурации на целевую модель.
 *
 * Служба соединяет уже сделанные части: читатель (факты о командах), X2
 * (последовательности цели), X4 (перенос модели и отчёт) и X3 (пакет на основе снимка
 * цели). Сама она решений о данных не принимает: имена зон и ячеек экрана передаёт
 * вызывающий (K4), факты о сигналах называет читатель, и там, где читатель факт не
 * называет, служба пишет причину, а не придумывает значение (правило 9).
 *
 * Документ источника служба не изменяет: результат — отдельный документ и отдельный
 * пакет, поэтому отмена или ошибка оставляет исходные модель, назначения и пакет
 * неизменными. Применяется результат только по подтверждению вызывающего; Undo
 * возвращает модель и пакет, которые были до переноса.
 */

#include "harmony/core/configCheck.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/error.h"
#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/keyMapping.h"
#include "harmony/core/modelMigration.h"
#include "harmony/core/modelMigrationIr.h"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace harmony {

/// Факты читателя об командах одного устройства — только подтверждённые читателем.
struct ReaderFacts {
    std::string deviceId;                 ///< устройство источника
    std::vector<SourceCommand> commands;  ///< команды в порядке документа
};

/**
 * @brief Собирает факты читателя по каждому устройству документа.
 * @param source Документ источника; не изменяется.
 * @param report Отчёт: сюда пишутся команды, факт о которых читатель не назвал.
 * @return Факты в порядке устройства; ничего, чего читатель не подтверждает, нет.
 */
[[nodiscard]] std::vector<ReaderFacts> readerFacts(const ConfigDocument& source,
                                                   MigrationReport& report);

/// Что передаёт службе вызывающий: документ, модель цели, имена оформления, снимок цели.
struct MigrationInput {
    const ConfigDocument& source;                 ///< конфигурация источника, не изменяется
    std::string targetModel;                      ///< id модели цели из каталога
    std::span<const std::string> profileKeys;     ///< зоны вида `Key` профиля цели, порядке файла
    std::span<const ScreenCell> deviceCells;      ///< ячейки экрана цели для кнопок устройств
    std::span<const ScreenCell> activityCells;    ///< ячейки экрана цели для кнопок активностей
    std::span<const std::uint8_t> baseEzHex;     ///< пусто для проекта, иначе снимок целевого пульта
};

/// Результат службы: перенесённая модель, отчёт, проверка и пакет цели.
struct MigrationRun {
    MigratedModel migrated;                 ///< перенесённая конфигурация и отчёт по ней
    std::vector<Problem> problems;          ///< проверка перенесённой конфигурации
    formats::SsirSequences table;           ///< последовательности цели в порядке переноса
    std::vector<std::uint8_t> package;      ///< проект или пакет цели; пусто при блокирующей ошибке

    /// Перенос готов к применению: отчёт ничего не потерял и проверка не нашла ошибок.
    /// Решение программы, его утверждает тест `ModelMigrationRun.ReadyOnlyWhenNothingIsLost`.
    [[nodiscard]] bool ready() const;
};

/// Проверяет наличие модели и писателя её семейства для подготовки переноса.
[[nodiscard]] Result<void> checkMigrationTarget(std::string_view targetModel);

/**
 * @brief Переносит документ на целевую модель и собирает пакет цели.
 * @param input Что передаёт вызывающий (имена оформления — Knowledge профиля, K4).
 * @return Результат; отказ — когда модели нет в каталоге, у семейства нет писателя,
 *         основа снимает другой пульт или читатель не подтверждает данные.
 */
[[nodiscard]] Result<MigrationRun> runModelMigration(const MigrationInput& input);

/// Фильтрует включённые элементы на копии, проверяет зависимости и экспортирует цель.
/// Исходный проект и ИК-таблицы не меняются.
[[nodiscard]] Result<MigrationRun> prepareRemoteExport(const MigrationInput& input);

/// Что Undo возвращает: модель и пакет, которые были у документа до переноса.
struct MigrationApply {
    ConfigDocument document;                    ///< документ цели (применённый перенос)
    std::string originalModel;                  ///< модель документа до переноса
    std::vector<std::uint8_t> originalPackage;  ///< .EZHex, которым Undo восстанавливает
};

/// Применяет результат службы к документу. Готовым считается только `run.ready()`.
[[nodiscard]] Result<MigrationApply> applyMigration(const ConfigDocument& source,
                                                    const MigrationRun& run);

/// Отменяет применение: документ снова такой, каким был до переноса.
[[nodiscard]] Result<ConfigDocument> undoMigration(const MigrationApply& applied);

} // namespace harmony
