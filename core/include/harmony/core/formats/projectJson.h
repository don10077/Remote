#pragma once

/**
 * @file projectJson.h
 * @brief Проект программы в JSON: модель конфигурации без потерь.
 *
 * Пишется в поле `config` файла `*.remote.json` v2 (см. remoteCapture.h). Отдельного
 * формата проекта нет: снятый с пульта файл и проект — один JSON. Проект отличается
 * тем, что в нём есть `config`, и он хранит отключённые устройства («не отправлять на
 * пульт»), которых в готовом конфиге для пульта нет.
 *
 * В JSON попадает всё, что хранит модель: свойства, пользователь, контроллеры, хеш
 * протоколов, устройства (кнопки, состояния, цифры, команды, паузы) и активности
 * (кнопки, шаги запуска, роли, питание). Порядок элементов сохраняется: модель хранит
 * его как порядок файла.
 *
 * @code
 * {
 *   "properties": [ { "name": "version", "value": "1.0" } ],
 *   "user": { "id": "0", "properties": [], "firstName": "", "lastName": "" },
 *   "controllers": [],
 *   "protocolsHash": "0x8595F4FF",
 *   "devices": [ { "id": "100", "type": "Television", "commands": [ … ] } ],
 *   "activities": [ … ]
 * }
 * @endcode
 */

#include "harmony/core/error.h"
#include "harmony/core/model/remoteConfig.h"

#include <string>
#include <string_view>

namespace harmony::formats {

/**
 * @brief Модель → JSON-объект проекта.
 * @param config Полная конфигурация.
 * @return Текст JSON-объекта (без внешних полей файла снятия).
 */
[[nodiscard]] std::string writeProjectConfig(const model::RemoteConfig& config);

/**
 * @brief JSON-объект проекта → модель.
 * @param json Текст объекта `config`.
 * @return Модель; ErrorCode::Format — не JSON-объект или испорченные данные.
 */
[[nodiscard]] Result<model::RemoteConfig> parseProjectConfig(std::string_view json);

} // namespace harmony::formats
