#pragma once

/**
 * @file modelMigrationIr.h
 * @brief X2: перенос команд 900 → 1100. Решения, принятые владельцем 26.11:
 *
 * 1. Общий повтор: ссылку на другую команду не переносим — слова, которые назвал читатель,
 *    становятся собственной копией варианта (27.11: ссылка убрана, команда отдельная).
 *    Пара слов `0x0001 0x0000`, которая закрывает кадр нажатия, сохраняется; точка повтора —
 *    первое слово копии, так её ставит файл. Предупреждать не о чем: поведение то же,
 *    файл чуть больше.
 * 2. Бит переключения: вторую «фотографию» строим только когда протокол знает, какой
 *    бит переключается. Фотографию без протокола переносим как есть и предупреждаем,
 *    что поведение может отличаться: выдумывать бит неоткуда.
 *
 * Факты о команде (протокол, бит, точка повтора) приходят из читателя протокола.
 * Единственное, что дополняется здесь: у записи удержания всегда есть точка повтора
 * (без неё прошивка 1100 молчит на кнопке `_Hold`). Если читатель её не назвал, повторяется
 * кадр, а у сигнала из повторённых кадров — один кадр. Тесты — `tests/modelMigrationIrTest.cpp`.
 */

#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/ir/irSignal.h"
#include "harmony/core/ir/nativeProtocol.h"
#include "harmony/core/model/remoteConfig.h"

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace harmony {

/// Факты об исходной команде для переноса.
struct SourceCommand {
    std::string name;                         ///< Имя команды в исходном документе
    ir::IrSignal signal;                      ///< Сигнал для преобразования Protocol Code.
    std::optional<std::string> protocol;      ///< nullopt — фотография без протокола
    std::optional<ir::IrSignal> toggleVariant; ///< Вторая фотография: протокол знает бит
    std::optional<std::size_t> repeatAt;      ///< Известная точка повтора внутри сигнала
    /// Слова общего повтора, которые назвал читатель (27.11: своя копия, а не ссылка).
    std::vector<std::uint16_t> sharedRepeatWords;
    int pressPreSilenceMs = 0; ///< Задержка перед нажатием из свойств устройства.
    int holdPreSilenceMs = 0;  ///< Задержка перед удержанием из свойств устройства.
    std::optional<formats::SsirSequence> nativePress{}; ///< Полная родная запись нажатия.
    std::optional<formats::SsirSequence> nativeHold{}; ///< Полная родная запись удержания.
};

/// Перенесённая команда: отдельные записи нажатия и удержания и предупреждения.
struct MigratedCommand {
    std::string name;
    formats::SsirSequence sequence;
    std::optional<model::SequenceRef> press; ///< Ссылка цели на последовательность нажатия
    std::optional<model::SequenceRef> hold;  ///< Ссылка цели на последовательность удержания
    std::vector<std::string> warnings;
    formats::SsirSequence holdSequence{}; ///< Отдельная запись удержания.

    /// @return Первое предупреждение или пустая строка.
    [[nodiscard]] std::string warning() const;
};

/**
 * @brief Переносит команды в формат цели по решениям владельца 26.11 и 27.11.
 * Родные Device Sequence сохраняются целиком, общий повтор становится локальным.
 * @param commands Исходные команды в порядке документа; слова общего повтора — те,
 *                которые назвал читатель (ссылки в формате цели нет).
 * @return По результату на каждую команду, в том же порядке.
 */
[[nodiscard]] std::vector<MigratedCommand> mapIrCommands(std::span<const SourceCommand> commands);

/**
 * @brief Восстанавливает Protocol Code только при совпадении полного поведения записи.
 * Проверяет оба состояния toggle, обычное нажатие и два цикла удержания.
 * @return Протокол и код либо причина, по которой конкретную команду перенести нельзя.
 */
[[nodiscard]] Result<ir::NativeCommand> protocolFromSequences(const SourceCommand& command);

/**
 * @brief Назначает перенесённым командам ссылки Press/Hold с номерами цели.
 *
 * Нумерация чередует нажатие и удержание каждой команды (press=2i, hold=2i+1):
 * прошивка 1100 молчит на последовательностях с большим локальным номером (замер:
 * 144 играет, 205 молчит), а родной порядок «сначала все нажатия, затем удержания»
 * сажает hold большого устройства за этот предел. Чередование держит удержания
 * первых команд в рабочей зоне; какие команды первыми — решает порядок в исходном
 * документе. Команда без последовательности ссылок не получает.
 * @param commands Команды в порядке переноса; ссылки записываются в них.
 * @param targetDevice Номер таблицы устройства цели в SsIr.bin.
 * @param firstSequence Номер первой свободной последовательности в этой таблице.
 */
void remapCommandReferences(std::span<MigratedCommand> commands, int targetDevice,
                            int firstSequence);

} // namespace harmony
