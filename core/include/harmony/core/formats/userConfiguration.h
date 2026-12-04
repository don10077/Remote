#pragma once

/**
 * @file userConfiguration.h
 * @brief Чтение UserConfiguration.xml — основного файла конфигурации пульта.
 *
 * Файл описывает устройства, их ИК-команды, кнопки экрана пульта и активности.
 * Корневой элемент <Root>, внутри: <Properties>, <User>, <Controller>,
 * <Device> × N, <Activity> × M, <Protocols>.
 *
 * Сейчас поддерживается чтение в модель и запись модели в XML (P1). Запись без потерь для
 * настоящего документа появится, когда модель получит поля, которых у неё пока нет (P0).
 */

#include "harmony/core/error.h"
#include "harmony/core/model/remoteConfig.h"

#include <filesystem>
#include <string>
#include <string_view>

namespace harmony::formats {

/// Имя файла конфигурации на пульте и в резервной копии.
inline constexpr std::string_view kUserConfigurationFileName = "UserConfiguration.xml";

/// Имя свойства, где формат источника переживает сохранение файла. В модели это решение — поле
/// `RemoteConfig::sourceFormat`; писатель восстанавливает свойство из поля, читатель переносит
/// свойство в поле и не оставляет его среди данных файла.
inline constexpr const char* kSourceFormatProperty = "SourceFormat";

/**
 * @brief Разбирает содержимое UserConfiguration.xml.
 * @param xml Текст файла в UTF-8.
 * @return Модель конфигурации или ошибка ErrorCode::Format с описанием,
 *         где именно файл не соответствует ожидаемой структуре.
 */
[[nodiscard]] Result<model::RemoteConfig> parseUserConfiguration(std::string_view xml);

/**
 * @brief Читает конфигурацию с диска.
 * @param path Путь к UserConfiguration.xml или к папке резервной копии, в которой он лежит.
 * @return Модель конфигурации; ошибка ErrorCode::NotFound, если файла нет,
 *         ErrorCode::Io — если его не удалось прочитать, ErrorCode::Format — если он испорчен.
 */
[[nodiscard]] Result<model::RemoteConfig> readUserConfiguration(const std::filesystem::path& path);

/**
 * @brief Пишет модель в текст UserConfiguration.xml.
 *
 * Пишет только то, что хранит модель: свойства, пользователя, контроллеры, устройства (кнопки,
 * состояния с действиями, цифры, команды), активности (кнопки, шаги запуска, роли, питание) и
 * хеш протоколов. Ничего не придумывает: пустые блоки, `<Delay>` без задержки и `<Transport>`
 * для инфракрасной команды не пишутся.
 *
 * @param config Модель конфигурации.
 * @return Текст файла в UTF-8 с объявлением XML.
 */
[[nodiscard]] std::string writeUserConfiguration(const model::RemoteConfig& config);

/// Каноническое имя типа устройства для прошивки UserXml (`MediaCenter` → `MediaCenterPC`).
[[nodiscard]] std::string_view firmwareDeviceType(std::string_view type);

/**
 * @brief Приводит имена типов устройств к тем, что понимает прошивка пульта.
 *
 * В файле с пульта встречаются старые имена (`MediaCenter`), а прошивка ждёт канонические
 * (`MediaCenterPC`). Меняются только `<Type>` устройств.
 * @param xml Текст UserConfiguration.xml; при ошибке остаётся прежним.
 */
[[nodiscard]] Result<void> normalizeFirmwareDeviceTypes(std::string& xml);

} // namespace harmony::formats
