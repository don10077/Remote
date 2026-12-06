/**
 * @file configDocumentTrim.cpp
 * @brief Команды, которые пульт не воспроизведёт, в пакет для пульта не кладутся.
 *
 * Прошивка Harmony 1000-й серии воспроизводит ИК-последовательности не более чем
 * ~173 слота (≈87 команд press+hold) на устройство — замер 06.12 на 1100 (см.
 * support/remote-limits.md); предел в каталоге — `maxCommandsPerDevice`. Команды
 * сверх предела в пакет не кладутся: на пульте они всё равно молчат. Исходная
 * конфигурация не меняется — исключение живёт только в копии для пульта
 * (activeConfiguration()) и в пакете переноса.
 *
 * Вместе с командой убираются все ссылки на неё, иначе проверка нашла бы кнопки с
 * несуществующими командами: кнопки устройств и активностей, шаги состояний, шаги
 * активностей, цифры цифровой клавиатуры, шаги макросов. Макрос, у которого не
 * осталось шагов, теряет и свою кнопку — осиротевшее определение подберёт
 * syncActionLists() при сборке файлов.
 */

#include "configDocumentImpl.h"

#include "actionLists.h"

#include "harmony/core/macro.h"
#include "harmony/core/remoteCatalog.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace harmony {
namespace detail {

namespace {

/// Действие кнопки «<устройство>_<команда>_<модификатор>» по частям; для макроса и
/// неизвестного имени команда пуста. Тот же разбор, что у проверки (configDocumentCheck).
std::pair<std::string, std::string> splitButtonAction(const std::string& actionId) {
    const auto first = actionId.find('_');
    if (first == std::string::npos) {
        return {actionId, {}};
    }
    const auto last = actionId.rfind('_');
    if (last == first) {
        return {actionId.substr(0, first), actionId.substr(first + 1)};
    }
    return {actionId.substr(0, first), actionId.substr(first + 1, last - first - 1)};
}

/// Ссылает ли шаг устройства на исключённую команду этого устройства.
bool sendsExcluded(const model::ActionStep& step, const std::string& deviceId,
                   const std::set<std::string>& excluded) {
    if (step.operation != "SendCommand") {
        return false;
    }
    const std::string target = modelParameter(step, "DeviceId");
    if (!target.empty() && target != deviceId) {
        return false;
    }
    return excluded.contains(modelParameter(step, "Command"));
}

} // namespace

std::map<std::string, std::set<std::string>> commandsExcludedFor(const model::RemoteConfig& config,
                                                                 std::string_view targetModel) {
    std::map<std::string, std::set<std::string>> excluded;
    const RemoteModel* target = catalogModel(targetModel);
    if (target == nullptr) {
        return excluded;
    }
    // Выключенные владельцем для этой модели — в любом количестве и при любом пределе.
    const std::string wanted = normalizedModelId(target->id);
    for (const auto& device : config.devices) {
        // «Не отправлять на пульт» убирается целиком и раньше — исключений не несёт.
        if (device.notSent) {
            continue;
        }
        auto& names = excluded[device.id];
        for (const auto& command : device.commands) {
            if (std::ranges::any_of(command.disabledFor,
                                    [&](const std::string& id) {
                                        return normalizedModelId(id) == wanted;
                                    })) {
                names.insert(command.name);
            }
        }
        // Сверх предела каталога — то, что пульт и так не воспроизведёт (замер 06.12).
        if (target->maxCommandsPerDevice != 0 &&
            device.commands.size() > static_cast<std::size_t>(target->maxCommandsPerDevice)) {
            for (std::size_t i = static_cast<std::size_t>(target->maxCommandsPerDevice);
                 i < device.commands.size(); ++i) {
                names.insert(device.commands[i].name);
            }
        }
    }
    // Устройства без исключений из карты — чтобы вызывающий не чистил пустые записи.
    for (auto it = excluded.begin(); it != excluded.end();) {
        if (it->second.empty()) {
            it = excluded.erase(it);
        } else {
            ++it;
        }
    }
    return excluded;
}

Result<void> removeExcludedCommands(ConfigDocument::Impl& impl,
                                    const std::map<std::string, std::set<std::string>>& excluded) {
    if (excluded.empty()) {
        return {};
    }

    // Кнопка уходит, если шлёт исключённую команду устройства или ссылается на мёртвый макрос.
    const auto buttonGone = [&excluded](const model::Button& button,
                                        const std::set<std::string>& deadMacros) {
        if (deadMacros.contains(button.actionId)) {
            return true;
        }
        if (button.actionId.empty()) {
            return false;
        }
        const auto [device, command] = splitButtonAction(button.actionId);
        if (command.empty()) {
            return false;
        }
        const auto found = excluded.find(device);
        return found != excluded.end() && found->second.contains(command);
    };

    // 1. Макросы: вынуть шаги, шлющие исключённые команды. Опустевшие макросы
    //    запомнить — их кнопки убираются, определения подберёт синхронизация файлов.
    std::set<std::string> deadMacros;
    {
        std::string& xml = impl.actionLists.empty() ? impl.embeddedActionLists : impl.actionLists;
        std::set<std::string> affected;
        for (const auto& [deviceId, commands] : excluded) {
            for (const auto& command : commands) {
                for (const auto& name : macroNamesUsingCommand(xml, deviceId, command)) {
                    affected.insert(name);
                }
            }
        }
        for (const auto& name : affected) {
            auto steps = readMacro(xml, name);
            if (!steps) {
                return std::unexpected(std::move(steps.error()));
            }
            Macro kept;
            for (const auto& step : *steps) {
                const auto found = excluded.find(step.deviceId);
                const bool dead = found != excluded.end() &&
                                  (found->second.contains(step.step.command) ||
                                   (step.step.kind == StateStep::Kind::Other &&
                                    sendsExcluded(step.step.modelStep, step.deviceId, found->second)));
                if (!dead) {
                    kept.push_back(step);
                }
            }
            if (kept.empty()) {
                deadMacros.insert(name);
                continue;
            }
            auto updated = writeMacro(xml, name, kept);
            if (!updated) {
                return std::unexpected(std::move(updated.error()));
            }
            xml = std::move(*updated);
        }
    }

    auto& config = impl.model;

    // 2. Устройства: команды, кнопки, шаги состояний, цифровая клавиатура.
    for (auto& device : config.devices) {
        const auto found = excluded.find(device.id);
        if (found == excluded.end()) {
            continue;
        }
        const auto& names = found->second;
        std::erase_if(device.commands,
                      [&names](const model::Command& command) { return names.contains(command.name); });
        for (auto& group : device.controlGroups) {
            std::erase_if(group.buttons,
                          [&buttonGone, &deadMacros](const model::Button& button) {
                              return buttonGone(button, deadMacros);
                          });
        }
        std::erase_if(device.controlGroups,
                      [](const model::ControlGroup& group) { return group.buttons.empty(); });
        for (auto& state : device.states) {
            for (auto& group : state.groups) {
                for (auto& action : group.actions) {
                    std::erase_if(action.steps,
                                  [&](const model::ActionStep& step) {
                                      return sendsExcluded(step, device.id, names);
                                  });
                }
                std::erase_if(group.actions,
                              [](const model::StateAction& action) { return action.steps.empty(); });
            }
            std::erase_if(state.groups,
                          [](const model::StateActionGroup& group) { return group.actions.empty(); });
        }
        if (device.numeric) {
            std::erase_if(device.numeric->keys,
                          [&](const std::pair<std::string, model::NumericKey>& key) {
                              return sendsExcluded(key.second.step, device.id, names);
                          });
        }
    }

    // 3. Активности: кнопки и шаги запуска.
    for (auto& activity : config.activities) {
        for (auto& group : activity.controlGroups) {
            std::erase_if(group.buttons,
                          [&buttonGone, &deadMacros](const model::Button& button) {
                              return buttonGone(button, deadMacros);
                          });
        }
        std::erase_if(activity.controlGroups,
                      [](const model::ControlGroup& group) { return group.buttons.empty(); });
        std::erase_if(activity.steps,
                      [&](const model::ActionStep& step) {
                          if (step.operation != "SendCommand") {
                              return false;
                          }
                          const std::string target = modelParameter(step, "DeviceId");
                          const auto found = excluded.find(target);
                          return found != excluded.end() &&
                                 found->second.contains(modelParameter(step, "Command"));
                      });
    }

    return {};
}

} // namespace detail

Result<void> ConfigDocument::trimCommandsFor(std::string_view targetModel) {
    const auto excluded = detail::commandsExcludedFor(impl_->model, targetModel);
    return detail::removeExcludedCommands(*impl_, excluded);
}

} // namespace harmony
