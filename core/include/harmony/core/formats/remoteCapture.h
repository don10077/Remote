#pragma once

/**
 * @file remoteCapture.h
 * @brief Конфигурация, снятая с пульта, и проект: один JSON-файл `*.remote.json`.
 *
 * @code
 * {
 *   "format": "harmony-remote-capture", "version": 2,
 *   "createdUtc": "2026-11-16T12:30:00Z", "program": "Harmony 0.9.0",
 *   "remote": { "id": "665", "model": "Harmony 665", "architecture": 14, "skin": 99,
 *               "protocol": 14, "softwareType": 0, "firmware": "2.2",
 *               "flash": "0x01:0x49", "board": "0.1.0" },
 *   "data":   { "container": "ezhex", "size": 123456, "sha256": "…", "base64": "…" },
 *   "target": "665",
 *   "config": { … модель проекта, см. projectJson.h … },
 *   "savedUtc": "2026-11-16T13:00:00Z"
 * }
 * @endcode
 * В `data` — байты в том виде, в каком их отдаёт чтение: `ezhex` — файл .EZHex
 * (заголовок и данные), `mh` — ZIP пультов MH (Description.xml и Result.EzHex).
 * Старый файл `*.hid.json` (`format = harmony-hid-backup`) читается как `raw`:
 * исходный образ памяти без контейнера; такие файлы больше не создаются.
 *
 * Версия 2 добавляет проект: `config` — модель, которую редактирует пользователь
 * (включая отключённые устройства), `target` — выбранная модель документа. Файл без
 * `config` — только снятая конфигурация; файл без `data` — новый проект, ещё не
 * связанный с пультом. Готовый конфиг для пульта — не этот JSON, а родной файл
 * формата (P6).
 *
 * Разбор проверяет целостность данных (размер и SHA-256), но не содержимое
 * контейнера: это делает транспорт (inspectCapture), которому доступен ZIP пультов MH.
 */

#include "harmony/core/error.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/model/remoteConfig.h"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace harmony::formats {

/// Что лежит в данных снятого файла.
enum class CaptureContainer {
    EzHex, ///< Файл .EZHex
    Mh,    ///< ZIP пультов MH
    Raw,   ///< Образ памяти без контейнера (только старые *.hid.json)
};

/// Снятая с пульта конфигурация, проект или и то и другое.
struct RemoteCapture {
    std::string createdUtc;   ///< Когда снято, ISO 8601 UTC («2026-11-16T12:30:00Z»)
    std::string program;      ///< Чем снято («Harmony 0.9.0»); пусто при записи — текущая версия
    std::string modelId;      ///< id модели из каталога («665»); пусто — неизвестна
    std::string model;        ///< Как модель назвал пульт («Harmony 665»)
    RemoteIdentity identity;  ///< Архитектура, skin, flash, плата, тип ПО
    int protocol = -1;        ///< Протокол обмена (PROTOCOL в EZHex); -1 — неизвестен
    std::string firmware;     ///< Версия прошивки («2.2»)
    CaptureContainer container = CaptureContainer::EzHex; ///< Вид данных
    Bytes data;               ///< Данные как сняты; пусто — проект без снятия
    std::uint32_t rawBase = 0; ///< Только Raw: адрес начала образа в памяти пульта
    std::string identityHex;  ///< Только Raw: исходный ответ пульта на запрос версии, hex
    bool legacy = false;      ///< Прочитан старый *.hid.json
    std::optional<std::string> target;         ///< v2: выбранная модель документа; нет — не выбрана
    std::optional<model::RemoteConfig> config; ///< v2: модель проекта; нет — файл только снят
    std::string savedUtc;                      ///< v2: когда проект сохранён; пусто — не было
};

/// Расширение файла снятой конфигурации.
inline constexpr std::string_view kRemoteCaptureExtension = ".remote.json";

/**
 * @brief Похоже ли содержимое на снятый файл (новый или старый *.hid.json).
 * @param json Содержимое файла.
 * @return true — JSON-объект с подходящим полем format; версию и данные не проверяет.
 */
[[nodiscard]] bool isRemoteCapture(std::string_view json);

/**
 * @brief Разбирает снятый файл или проект и проверяет целостность данных.
 * @param json Содержимое `*.remote.json` или старого `*.hid.json`.
 * @return Снятая конфигурация; ErrorCode::Format — не тот файл, нет полей, Base64 испорчен,
 *         размер или SHA-256 не сходятся, нет ни данных, ни проекта; ErrorCode::Unsupported —
 *         другая версия формата. Версия 1 читается как раньше (без `config`).
 */
[[nodiscard]] Result<RemoteCapture> parseRemoteCapture(std::string_view json);

/**
 * @brief Собирает `*.remote.json` версии 2: размер и SHA-256 считаются по данным.
 * @param capture Снятая конфигурация, проект или оба; container Raw не пишется.
 * @return Текст JSON; ErrorCode::Unsupported — Raw (старый формат только читается),
 *         ErrorCode::Format — нет ни данных, ни проекта.
 */
[[nodiscard]] Result<std::string> writeRemoteCapture(const RemoteCapture& capture);

/**
 * @brief Время в виде ISO 8601 UTC с точностью до секунды («2026-11-16T12:30:00Z»).
 * @param time Момент.
 */
[[nodiscard]] std::string utcTimestamp(std::chrono::system_clock::time_point time);

/**
 * @brief Имя файла по умолчанию: «Harmony-665-20261116-1530.remote.json».
 * @param modelId id модели; пусто — «remote».
 * @param localTime Местное время снятия: год, месяц, день, час, минута.
 */
[[nodiscard]] std::string captureFileName(std::string_view modelId, int year, int month, int day, int hour,
                                          int minute);

/// @return Имя вида данных для JSON («ezhex», «mh», «raw»).
[[nodiscard]] std::string_view containerName(CaptureContainer container);

} // namespace harmony::formats
