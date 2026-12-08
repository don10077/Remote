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

/**
 * @brief Команда pair: открывает окно сопряжения модуля Z-Wave на подключённом пульте.
 *
 * Пульт ищет расширитель @p wait секунд; пользователь переводит модуль в режим
 * сопряжения во время поиска. После успеха MAC появляется только после повторного
 * чтения конфигурации (XmlUserRfSetting.xml).
 * @return 0 — модуль найден, 1 — не найден за отведённое время, 2 — ошибка связи.
 */
int runPair(const std::string& host, int waitSeconds);

/**
 * @brief Команда rf: сообщение в канал событий пульта (порт 1100) и ответы на него.
 * @param host Адрес пульта.
 * @param event Готовое сообщение (начинается с «<») или имя события вида «RF:AddReceiver»;
 *              пусто — только слушать, ничего не отправляя.
 * @param listenSeconds Сколько слушать ответы.
 * @return 0 — связь была, 2 — ошибка связи.
 */
int runRf(const std::string& host, std::string_view event, int listenSeconds);

/**
 * @brief Команда get: выгрузка файла со службы настроек пульта (порт 80) в локальный файл.
 * @param host Адрес пульта.
 * @param path Путь запроса на пульте.
 * @param outFile Куда записать тело ответа (байты как есть).
 * @return 0 — записано, 2 — связь или ответ не годятся, 1 — аргументы.
 */
int runGet(const std::string& host, const std::string& path, const std::filesystem::path& outFile);

/**
 * @brief Команда ftp: выгрузка файла с FTP-сервера пульта (порт 21) в локальный файл.
 * @param host Адрес пульта.
 * @param path Путь на пульте.
 * @param outFile Куда записать байты файла.
 * @return 0 — записано, 2 — связь или отказ сервера, 1 — аргументы.
 */
int runFtp(const std::string& host, const std::string& path, const std::filesystem::path& outFile);

/**
 * @brief Команда ftp-put: загрузка локального файла на FTP-сервер пульта (порт 21).
 * @param host Адрес пульта.
 * @param inFile Откуда читать байты.
 * @param path Путь на пульте.
 * @return 0 — отправлено, 2 — связь или отказ сервера, 1 — аргументы.
 */
int runFtpPut(const std::string& host, const std::filesystem::path& inFile, const std::string& path);

} // namespace harmony::cli
