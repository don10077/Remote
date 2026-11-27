#pragma once

/**
 * @file modelMigrationPackage.h
 * @brief X3: пакет целевой модели на основе снимка самого целевого пульта.
 *
 * При переносе с другой модели нельзя брать платформенное состояние из исходного
 * файла: настройки экземпляра, RF-привязка и служебные файлы принадлежат целевому
 * пульту. Поэтому основа — снимок цели, а из переносимого документа берутся только
 * пользовательские данные: `UserConfiguration.xml` и записанные последовательности
 * `SsIr.bin`.
 *
 * Файлы исходного формата (`ActionLists.xml`, `IrProto.bin`) в целевой пакет не
 * попадают: у Device Sequence определения действий встроены в XML, а таблицы
 * протоколов нет. Исходные байты не изменяются — функция только читает их.
 */

#include "harmony/core/error.h"

#include <cstdint>
#include <span>
#include <vector>

namespace harmony {

class ConfigDocument;

/**
 * @brief Собирает .EZHex целевой модели из снимка цели и перенесённого документа.
 *
 * Заголовок и identity берутся из основы: результат должен открываться как пульт
 * цели, а не как источник. Из основы сохраняются все файлы, кроме пользовательских:
 * `SsRf.bin`, `RamInitialise.bin`, файлы `platformconfig/…`, скрипты установки и манифест.
 * `UserConfiguration.xml` и `SsIr.bin` заменяются данными @p migrated; если у
 * перенесённого документа нет `SsIr.bin`, запись основы удаляется — чужие
 * последовательности не должны остаться рядом с новыми командами.
 *
 * @param baseEzHex Снимок целевого пульта (файл .EZHex).
 * @param migrated Перенесённый документ; читается, но не изменяется.
 * @return Байты пакета; ErrorCode::Format — основа или документ не разбираются,
 *         в документе нет `UserConfiguration.xml`; ErrorCode::Unsupported — основа
 *         не называет модель каталога или семейство в её заголовке противоречит
 *         каталогу (подтверждённой основы для новой модели нет).
 */
[[nodiscard]] Result<std::vector<std::uint8_t>> buildTargetPackage(
    std::span<const std::uint8_t> baseEzHex, const ConfigDocument& migrated);

} // namespace harmony
