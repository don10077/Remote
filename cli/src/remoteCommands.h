#pragma once

/**
 * @file remoteCommands.h
 * @brief Команды, работающие с подключённым пультом: backup, write, learn, settings, set, log, shell.
 */

#include <filesystem>
#include <string>
#include <string_view>

namespace harmony::cli {

/// Команда backup: конфигурация с пульта → файл .EZHex (существующий файл не затирается).
int runBackup(const std::filesystem::path& file, const std::string& host);

/**
 * @brief Команда write: проверка, резервная копия с пульта, отличия, запись.
 * @param path Что записать.
 * @param host Адрес пульта.
 * @param force Писать и с ошибками проверки, и если копию с пульта не удалось разобрать.
 * @param experimental Разрешение владельца на один экспериментальный прогон модели (D3).
 * @param noBackup Писать без копии: при экспериментальном прогоне — всегда, вне его только
 *                когда точка возврата названа и существует (I12).
 * @param returnPoint Файл, куда конфигурация пульта уже сохранена.
 * @return 0 — записано, 2 — ошибка, 3 — в конфигурации ошибки (без --force).
 */
int runWrite(const std::filesystem::path& path, const std::string& host, bool force,
             bool experimental = false, bool noBackup = false,
             const std::filesystem::path& returnPoint = {});

/// Команда learn: выучить сигнал родного пульта и напечатать протокол и длительности.
int runLearn(const std::string& host);

/// Команда settings: настройки пульта — подключённого (@p path пуст) или в файле.
int runSettings(const std::filesystem::path& path, const std::string& host);

/// Команда set: меняет настройку на пульте (@p path пуст) или в файле .EZHex.
int runSet(std::string_view key, const std::string& value, const std::filesystem::path& path,
           const std::string& host);

/// Команда log (@p command пуст) или shell: вывод команды в консоли пульта.
int runShell(const std::string& command, const std::string& host);

} // namespace harmony::cli
