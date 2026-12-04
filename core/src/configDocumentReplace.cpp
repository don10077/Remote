/**
 * @file configDocumentReplace.cpp
 * @brief Замена устройства в активностях и подбор команд нового устройства.
 */

#include "actionLists.h"
#include "configDocumentImpl.h"
#include "harmony/core/deviceReplacement.h"
#include "harmony/core/macro.h"

#include <algorithm>
#include <cctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace harmony {

namespace {

using detail::modelParameter;
using detail::syncActivityInputs;

/// Параметр шага модели по имени; пусто — параметра нет.
void setModelParameter(model::ActionStep& step, const std::string& name, const std::string& value) {
    for (auto& [key, current] : step.parameters) {
        if (key == name) {
            current = value;
            return;
        }
    }
}


/// Имя без регистра, пробелов, «_» и «-»: «Volume_Up» = «volume up» = «VolumeUp».
std::string normalized(const std::string& name) {
    std::string out;
    for (const unsigned char c : name) {
        if (c != ' ' && c != '_' && c != '-') {
            out += static_cast<char>(std::tolower(c));
        }
    }
    return out;
}

/// Привычные синонимы — к одному имени: «Mute» = «VolumeMute», «1» = «Number1»…
std::string canonical(const std::string& name) {
    std::string n = normalized(name);
    for (const char* prefix : {"number", "digit", "num"}) {
        if (n.starts_with(prefix) && n.size() == std::string_view(prefix).size() + 1 &&
            std::isdigit(static_cast<unsigned char>(n.back())) != 0) {
            return n.substr(n.size() - 1);
        }
    }
    static const std::map<std::string, std::string> aliases = {
        {"volumemute", "mute"},       {"mutetoggle", "mute"},       {"power", "powertoggle"},
        {"standby", "powertoggle"},   {"volup", "volumeup"},        {"voldown", "volumedown"},
        {"volumeplus", "volumeup"},   {"volumeminus", "volumedown"}, {"chup", "channelup"},
        {"chdown", "channeldown"},    {"channelplus", "channelup"}, {"channelminus", "channeldown"},
        {"ok", "select"},             {"enter", "select"},          {"up", "directionup"},
        {"down", "directiondown"},    {"left", "directionleft"},    {"right", "directionright"},
        {"return", "back"},           {"prev", "skipback"},         {"next", "skipforward"},
        {"ff", "fastforward"},        {"rew", "rewind"},            {"source", "inputnext"},
        {"input", "inputnext"},       {"epg", "guide"},             {"exit", "exit"},
    };
    const auto it = aliases.find(n);
    return it != aliases.end() ? it->second : n;
}

/// Действие кнопки «<устройство>_<команда>_<модификатор>» по частям.
struct ActionParts {
    std::string device;
    std::string command;
    std::string modifier;
};

ActionParts split(const std::string& actionId) {
    const auto first = actionId.find('_');
    const auto last = actionId.rfind('_');
    if (first == std::string::npos || last <= first) {
        return {actionId, {}, {}};
    }
    return {actionId.substr(0, first), actionId.substr(first + 1, last - first - 1), actionId.substr(last + 1)};
}

} // namespace

std::vector<std::pair<std::string, int>> ConfigDocument::usedDeviceCommands(
    const std::string& deviceId, const std::vector<std::string>& activities) const {
    std::map<std::string, int> used;
    for (const auto& activity : impl_->model.activities) {
        if (activity.isPowerOff() ||
            (!activities.empty() && std::ranges::find(activities, activity.id) == activities.end())) {
            continue;
        }
        for (const auto& group : activity.controlGroups) {
            for (const auto& button : group.buttons) {
                if (isMacroAction(button.actionId)) {
                    // Команды шагов макроса тоже нужно сопоставить при замене.
                    if (auto steps = macro(button.actionId)) {
                        for (const MacroStep& item : *steps) {
                            if (item.deviceId == deviceId && item.step.kind == StateStep::Kind::Command) {
                                ++used[item.step.command];
                            }
                        }
                    }
                    continue;
                }
                const ActionParts parts = split(button.actionId);
                if (parts.device == deviceId && !parts.command.empty()) {
                    ++used[parts.command];
                }
            }
        }
        for (const auto& step : activity.steps) {
            if (step.operation == "SendCommand" && modelParameter(step, "DeviceId") == deviceId) {
                ++used[modelParameter(step, "Command")];
            }
        }
    }
    return {used.begin(), used.end()};
}

std::string ConfigDocument::matchDeviceCommand(const std::string& newId, const std::string& command) const {
    const model::Device* device = impl_->model.findDevice(newId);
    if (device == nullptr) {
        return {};
    }
    if (device->findCommand(command) != nullptr) {
        return command;
    }
    for (const auto& own : device->commands) {
        if (normalized(own.name) == normalized(command)) {
            return own.name;
        }
    }
    for (const auto& own : device->commands) {
        if (canonical(own.name) == canonical(command)) {
            return own.name;
        }
    }
    return {};
}

namespace {

/// Что нужно этапам замены: устройства, подбор команд и отчёт.
struct ReplaceContext {
    std::string oldId;
    std::string newId;
    std::vector<std::string> newInputs;           ///< Входы нового устройства
    bool newPowerControlled = false;              ///< Питание нового включает пульт
    std::function<std::string(const std::string&)> mapped; ///< Команда нового; пусто — убрать
    DeviceReplacementReport* report = nullptr;
};

/// Шаг активности в модели: команда — сопоставленная, вход/питание — по новому устройству.
bool retargetStep(model::ActionStep& step, const ReplaceContext& context, int& moved) {
    const std::string_view kind = step.operation;
    bool keep = true;
    if (kind == "SendCommand") {
        const std::string command = context.mapped(modelParameter(step, "Command"));
        keep = !command.empty();
        if (keep) {
            setModelParameter(step, "Command", command);
            ++moved;
        } else {
            ++context.report->removed;
        }
    } else if (kind == "SetValue" && modelParameter(step, "State") == "Input") {
        keep = std::ranges::find(context.newInputs, modelParameter(step, "Value")) != context.newInputs.end();
        if (!keep) {
            ++context.report->inputsLost;
        }
    } else if (kind == "SetValue" && modelParameter(step, "State") == "Power") {
        keep = context.newPowerControlled; // вручную — пульт его не включает
    }
    if (keep) {
        setModelParameter(step, "DeviceId", context.newId);
    }
    return keep;
}

/// Кнопки-макросы активностей, которые затрагивает замена.
std::set<std::string> activityMacros(const model::RemoteConfig& config,
                                     const std::function<bool(const std::string&)>& included) {
    std::set<std::string> macros;
    for (const auto& activity : config.activities) {
        if (activity.isPowerOff() || !included(activity.id)) {
            continue;
        }
        for (const auto& group : activity.controlGroups) {
            for (const auto& button : group.buttons) {
                if (isMacroAction(button.actionId)) {
                    macros.insert(button.actionId);
                }
            }
        }
    }
    return macros;
}

/**
 * @brief Перевести шаги макросов на новое устройство.
 *
 * Шаги живут в ActionLists.xml, поэтому правятся до UserConfiguration.xml, а применяются
 * только вместе с ним (как в setMacro): документ здесь не меняется.
 */
Result<detail::MacroChanges> replaceInMacros(const ConfigDocument::Impl& impl,
                                             const std::set<std::string>& macros,
                                             const ReplaceContext& context) {
    detail::MacroRetarget retarget;
    retarget.oldId = context.oldId;
    retarget.newId = context.newId;
    retarget.newInputs = context.newInputs;
    retarget.newPowerControlled = context.newPowerControlled;
    retarget.mapped = context.mapped;
    auto files = detail::currentFiles(impl);
    if (!files) {
        return std::unexpected(std::move(files.error()));
    }
    auto result = detail::retargetMacros(files->actionLists, macros, retarget);
    if (!result) {
        return result;
    }
    // Счётчики переноса шагов — часть отчёта о замене устройства.
    context.report->macroSteps += result->counts.steps;
    context.report->removed += result->counts.removed;
    context.report->inputsLost += result->counts.inputsLost;
    return result;
}

/**
 * @brief Питание: новое включается, если включалось прежнее (или уже само); прежнее — выключено.
 * @return true — активность изменилась.
 */
bool replacePower(model::Activity& activity, const std::string& oldId, const std::string& newId) {
    const bool oldOn = std::ranges::find(activity.powerOn, oldId) != activity.powerOn.end();
    const bool newOn = std::ranges::find(activity.powerOn, newId) != activity.powerOn.end() ||
                       std::ranges::find(activity.powerOff, newId) != activity.powerOff.end();
    const bool listed = oldOn || std::ranges::find(activity.powerOff, oldId) != activity.powerOff.end();
    std::erase(activity.powerOn, oldId);
    std::erase(activity.powerOff, oldId);
    std::erase(activity.powerOn, newId);
    std::erase(activity.powerOff, newId);
    if (listed) {
        // «Вкл» — перед всеми «Выкл», как пишет пульт (писатель держит такое деление).
        if (oldOn || newOn) {
            activity.powerOn.push_back(newId);
        } else {
            activity.powerOff.push_back(newId);
        }
        // Прежнее — выключено (оно остаётся в конфигурации).
        activity.powerOff.push_back(oldId);
    } else if (newOn) {
        activity.powerOn.push_back(newId);
    }
    return listed;
}

/// Роли активности — новому устройству; true — активность изменилась.
bool replaceRoles(model::Activity& activity, const std::string& oldId, const std::string& newId) {
    bool touched = false;
    for (auto& role : activity.roles) {
        if (role.deviceId == oldId) {
            role.deviceId = newId;
            touched = true;
        }
    }
    return touched;
}

/// Шаги запуска: команды — сопоставленные, входы — если есть у нового; true — активность изменилась.
bool replaceEnterActions(model::Activity& activity, const ReplaceContext& context) {
    bool touched = false;
    for (auto step = activity.steps.begin(); step != activity.steps.end();) {
        if (modelParameter(*step, "DeviceId") == context.oldId) {
            touched = true;
            if (!retargetStep(*step, context, context.report->steps)) {
                step = activity.steps.erase(step);
                continue;
            }
        }
        ++step;
    }
    // Входы — производные от шагов: после правки пересобираются, как при разборе файла.
    if (touched) {
        syncActivityInputs(activity);
    }
    return touched;
}

/// Кнопки активности, аппаратные и экранные; true — активность изменилась.
bool replaceButtons(model::Activity& activity, const ReplaceContext& context,
                    const detail::MacroChanges& macros) {
    bool touched = false;
    DeviceReplacementReport& report = *context.report;
    for (auto& group : activity.controlGroups) {
        for (auto button = group.buttons.begin(); button != group.buttons.end();) {
            const ActionParts parts = split(button->actionId);
            if (macros.emptied.contains(button->actionId)) {
                // Макрос слал только команды, которых у нового нет.
                touched = true;
                button = group.buttons.erase(button);
                ++report.removed;
            } else if (macros.changed.contains(button->actionId)) {
                touched = true; // шаги поменялись в ActionLists.xml
                ++button;
            } else if (parts.device == context.oldId) {
                touched = true;
                const std::string command = context.mapped(parts.command);
                if (command.empty()) {
                    button = group.buttons.erase(button);
                    ++report.removed;
                } else {
                    button->actionId =
                        context.newId + "_" + command + "_" + (parts.modifier.empty() ? "Hold" : parts.modifier);
                    ++report.buttons;
                    ++button;
                }
            } else {
                ++button;
            }
        }
    }
    return touched;
}

} // namespace

Result<DeviceReplacementReport> ConfigDocument::replaceDevice(const DeviceReplacement& replacement) {
    const model::RemoteConfig& config = impl_->model;
    const model::Device* oldDevice = config.findDevice(replacement.oldId);
    const model::Device* newDevice = config.findDevice(replacement.newId);
    if (oldDevice == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {replacement.oldId});
    }
    if (newDevice == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {replacement.newId});
    }
    if (replacement.oldId == replacement.newId) {
        return makeError(ErrorCode::Format, "the device cannot replace itself");
    }

    DeviceReplacementReport report;
    ReplaceContext context;
    context.oldId = replacement.oldId;
    context.newId = replacement.newId;
    context.newInputs = newDevice->inputs;
    context.newPowerControlled = newDevice->powerControlled;
    // Таблица команд: заданное пользователем, остальное — подбором.
    context.mapped = [&](const std::string& command) {
        if (const auto it = replacement.commands.find(command); it != replacement.commands.end()) {
            return newDevice->findCommand(it->second) != nullptr ? it->second : std::string();
        }
        return matchDeviceCommand(replacement.newId, command);
    };
    context.report = &report;
    const auto included = [&replacement](const std::string& activityId) {
        return replacement.activities.empty() ||
               std::ranges::find(replacement.activities, activityId) != replacement.activities.end();
    };

    auto macros = replaceInMacros(*impl_, activityMacros(config, included), context);
    if (!macros) {
        return std::unexpected(std::move(macros.error()));
    }

    auto changed = detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        for (auto& activity : updated.activities) {
            if (activity.isPowerOff() || !included(activity.id)) {
                continue;
            }
            // Все этапы — без короткого замыкания: каждый правит своё.
            bool touched = replacePower(activity, context.oldId, context.newId);
            touched = replaceRoles(activity, context.oldId, context.newId) || touched;
            touched = replaceEnterActions(activity, context) || touched;
            touched = replaceButtons(activity, context, *macros) || touched;
            if (touched) {
                ++report.activities;
            }
        }
        return {};
    });
    if (!changed) {
        return std::unexpected(std::move(changed.error()));
    }
    if (!macros->actionLists.empty()) {
        impl_->actionLists = std::move(macros->actionLists);
    }
    if (replacement.removeOld && activitiesUsingDevice(context.oldId).empty()) {
        if (auto removed = removeDevice(context.oldId); removed) {
            report.oldRemoved = true;
        }
    }
    return report;
}

} // namespace harmony
