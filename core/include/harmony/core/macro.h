#pragma once

/**
 * @file macro.h
 * @brief Макрос: кнопка, которая выполняет несколько шагов подряд.
 *
 * Обычная кнопка ссылается на действие «<устройство>_<команда>_Hold» — одну команду.
 * Кнопка-макрос ссылается на своё действие в ActionLists.xml с несколькими <Action>:
 * @code
 *   <ActionList name="79016674_macro_1">
 *     <Action>…SendCommand DeviceId=92555930 Command=PowerToggle…</Action>
 *     <Action>…SendDelay DeviceId=92555930 Delay=2000…</Action>
 *     <Action>…SendCommand DeviceId=82969357 Command=InputHdmi1…</Action>
 *   </ActionList>
 * @endcode
 * Пульт выполняет все действия списка по порядку (HAO.lua, handleAction: SendCommand,
 * SendDelay, SetValue, SendNumber). Имя «<владелец>_macro_<N>» — наше; действия с
 * другими именами программа не создаёт и не удаляет.
 */

#include "harmony/core/deviceStates.h"

#include <string>
#include <string_view>
#include <vector>

namespace harmony {

/// Шаг макроса: шаг действия (команда, пауза, перевод состояния) и устройство.
struct MacroStep {
    std::string deviceId;
    StateStep step;

    bool operator==(const MacroStep&) const = default;
};

/// Шаги макроса по порядку.
using Macro = std::vector<MacroStep>;

/**
 * @brief Действия (<Action>) → шаги с устройством.
 *
 * Обратное к actionStepsOf(): команда, пауза и перевод состояния разбираются в
 * StateStep, незнакомая операция сохраняется целиком. Так читаются шаги запуска
 * активности, которые в файле лежат прямо в <EnterActions>.
 */
[[nodiscard]] Macro macroOf(const std::vector<model::ActionStep>& steps);

/**
 * @brief Шаги с устройством → действия (<Action>) в порядке, в котором их пишет конфигурация.
 */
[[nodiscard]] std::vector<model::ActionStep> actionStepsOf(const Macro& steps);

/// @return true, если действие кнопки — макрос этой программы («<id>_macro_<N>»).
[[nodiscard]] bool isMacroAction(std::string_view actionId);

} // namespace harmony
