#pragma once

/**
 * @file migrationCommands.h
 * @brief Команда `migrate`: перенос конфигурации на целевую модель, отчёт, пакет и запись.
 */

#include <cstddef>
#include <span>
#include <string>

namespace harmony::cli {

/**
 * @brief Выполняет `harmony-cli migrate <source> <target-model> …`.
 * @param args Аргументы: `migrate <источник> <модель цели> [--base …] [--profile …] [--out …]
 *             [--yes] [--experimental]`.
 * @param host Адрес пульта для записи.
 * @return 0 — перенос готов (и записан по `--yes`), 1 — неверные аргументы,
 *         2 — ошибка, 3 — файл не готов к записе (отчёт назвал потери или проверка нашла ошибки).
 */
int runMigrationCommand(std::span<char*> args, const std::string& host);

} // namespace harmony::cli
