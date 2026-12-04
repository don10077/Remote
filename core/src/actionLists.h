#pragma once

/**
 * @file actionLists.h
 * @brief ActionLists.xml: что именно делает каждая кнопка пульта.
 *
 * Кнопка в UserConfiguration.xml ссылается на действие по имени (<ActionId>),
 * а само действие описано в ActionLists.xml:
 * @code
 * <ActionList name="92555930_Menu_Hold"><Action><Target>Device</Target><Operation>
 *   <Name>SendCommand</Name><Parameter name="DeviceId">92555930</Parameter>
 *   <Parameter name="Command">Menu</Parameter><Parameter name="Modifier">Hold</Parameter>
 * </Operation></Action></ActionList>
 * @endcode
 * Имя всегда «<устройство>_<команда>_<Hold|Press>», поэтому файл полностью
 * выводится из конфигурации: при сохранении в нём остаются действия всех
 * кнопок, лишние убираются, недостающие добавляются в конец. Если ничего не
 * менялось, файл остаётся байт в байт прежним.
 */

#include "harmony/core/error.h"
#include "harmony/core/macro.h"
#include "harmony/core/model/remoteConfig.h"

#include <functional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace harmony::detail {

/// Имя файла действий в папке конфигурации.
inline constexpr std::string_view kActionListsFileName = "ActionLists.xml";

/**
 * @brief Приводит ActionLists.xml в соответствие с кнопками конфигурации.
 * @param existing Текущий текст файла; пусто — файла нет, он создаётся заново.
 * @param config Конфигурация: действия берутся из кнопок устройств и активностей.
 * @param protocolHash Хеш протоколов («0x…») для свойства и <Protocols><Hash>; пусто — не трогать.
 * @param lastUpdated Значение LastUpdated для нового файла.
 * @return Текст файла; ErrorCode::Format, если существующий файл не разбирается.
 */
[[nodiscard]] Result<std::string> syncActionLists(const std::string& existing,
                                                  const model::RemoteConfig& config,
                                                  const std::string& protocolHash,
                                                  const std::string& lastUpdated);

/**
 * @brief Приводит встроенные определения действий в UserConfiguration.xml в
 *        соответствие с кнопками.
 *
 * Семейство 1100 хранит определения не в отдельном файле, а элементами `<ActionList>` в корне
 * UserConfiguration.xml. Правила те же, что у `syncActionLists()`: свои определения без кнопок
 * убираются, недостающие добавляются в конец корня, имена другого вида не трогаются.
 * @param xml Текст UserConfiguration.xml.
 * @param config Конфигурация: действия берутся из кнопок устройств и активностей.
 * @return Текст XML; если менять нечего — исходный текст байт в байт. ErrorCode::Format —
 *         текст не разбирается или в нём нет корня `<Root>`.
 */
[[nodiscard]] Result<std::string> syncEmbeddedActionLists(const std::string& xml,
                                                          const model::RemoteConfig& config);

/**
 * @brief Вынимает <ActionList> из корня UserConfiguration.xml в отдельный ActionLists.xml.
 *
 * Семейство 1100 хранит определения действий внутри UserConfiguration.xml. Документ держит
 * их отдельной строкой, а писатель добавляет обратно; модель при этом остаётся без XML.
 * @param userConfigurationXml Текст UserConfiguration.xml.
 * @return Корень с одним <ActionList> на каждое определение; пусто — определений нет.
 */
[[nodiscard]] Result<std::string> extractEmbeddedActionLists(std::string_view userConfigurationXml);

/**
 * @brief Добавляет <ActionList> из actionLists в корень UserConfiguration.xml.
 * @param userConfigurationXml Текст UserConfiguration.xml (обычно вывод писателя модели).
 * @param actionListsXml Определения действий; пусто — текст не меняется.
 * @return Текст с определениями в конце корня.
 */
[[nodiscard]] Result<std::string> embedActionLists(std::string_view userConfigurationXml,
                                                   std::string_view actionListsXml);

/// Имена всех <ActionList> файла.
[[nodiscard]] Result<std::set<std::string>> actionListNames(std::string_view actionListsXml);

/// Шаги макроса по имени действия; NotFound — такого списка нет.
[[nodiscard]] Result<Macro> readMacro(std::string_view actionListsXml, const std::string& actionId);

/// Добавляет или заменяет <ActionList name=…> шагами макроса; возвращает новый текст файла.
[[nodiscard]] Result<std::string> writeMacro(std::string_view actionListsXml,
                                             const std::string& name, const Macro& steps);

/// Имена макросов, которые шлют команду @p deviceId / @p command.
[[nodiscard]] std::vector<std::string> macroNamesUsingCommand(std::string_view actionListsXml,
                                                              const std::string& deviceId,
                                                              const std::string& command);

/// Что нужно переносу шагов макросов на новое устройство.
struct MacroRetarget {
    std::string oldId;
    std::string newId;
    std::vector<std::string> newInputs;
    bool newPowerControlled = false;
    std::function<std::string(const std::string&)> mapped; ///< Команда нового; пусто — убрать
};

/// Счётчики переноса макросов для отчёта замены устройства.
struct MacroRetargetCounts {
    int steps = 0;      ///< Команд переведено
    int removed = 0;    ///< Шагов убрано: команда не подобралась
    int inputsLost = 0; ///< Входов потеряно
};

/// Итог правки макросов.
struct MacroChanges {
    std::string actionLists;       ///< Новый ActionLists.xml; пусто — макросы не менялись
    std::set<std::string> changed; ///< Макросы, шаги которых поменялись
    std::set<std::string> emptied; ///< Макросы без шагов: их кнопки убираются
    MacroRetargetCounts counts;    ///< Что попало в отчёт
};

/**
 * @brief Переводит шаги макросов с прежнего устройства на новое.
 * @param actionListsXml Текущий ActionLists.xml.
 * @param names Макросы, которые затрагивает замена.
 * @param context Прежнее и новое устройство, подбор команд.
 * @return Новый файл, изменённые и опустевшие макросы; ErrorCode::Format — файл не разбирается.
 */
[[nodiscard]] Result<MacroChanges> retargetMacros(std::string_view actionListsXml,
                                                  const std::set<std::string>& names,
                                                  const MacroRetarget& context);

} // namespace harmony::detail
