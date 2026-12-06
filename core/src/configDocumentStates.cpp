/**
 * @file configDocumentStates.cpp
 * @brief Питание и входы устройства: чтение, правка и заготовка по именам команд.
 */

#include "configDocumentImpl.h"
#include "harmony/core/deviceStates.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <set>

namespace harmony {

namespace {

using detail::enablePowerOff;
using detail::modelParameter;
using detail::setModelProperty;
using detail::syncDeviceFields;

constexpr const char* kPower = "Power";
constexpr const char* kInput = "Input";

int number(const std::string& text) {
    try {
        return std::max(0, std::stoi(text));
    } catch (...) {
        return 0;
    }
}

/// Шаг модели → шаг состояния: знакомые операции — по полям, прочее — как шаг модели.
StateStep stateStepOf(const model::ActionStep& step) {
    StateStep out;
    const std::string_view name = step.operation;
    if (name == "SendCommand") {
        out.kind = StateStep::Kind::Command;
        out.command = modelParameter(step, "Command");
        out.hold = modelParameter(step, "Modifier") == "Hold";
        out.durationMs = number(modelParameter(step, "Duration"));
    } else if (name == "SendDelay") {
        out.kind = StateStep::Kind::Delay;
        out.delayMs = number(modelParameter(step, "Delay"));
    } else if (name == "SetValue") {
        out.kind = StateStep::Kind::SetValue;
        out.state = modelParameter(step, "State");
        out.value = modelParameter(step, "Value");
    } else {
        out.kind = StateStep::Kind::Other;
        out.modelStep = step;
    }
    return out;
}

/// Шаги модели → последовательность шагов состояния.
StateSequence sequenceOf(const std::vector<model::ActionStep>& steps) {
    StateSequence out;
    for (const auto& step : steps) {
        out.push_back(stateStepOf(step));
    }
    return out;
}

/// Шаг состояния → шаг модели: Target Device, параметры в том же порядке, что пишет писатель.
model::ActionStep stepToModel(const StateStep& step, const std::string& deviceId) {
    model::ActionStep out;
    out.target = "Device";
    switch (step.kind) {
    case StateStep::Kind::Command:
        out.operation = "SendCommand";
        out.parameters = {{"DeviceId", deviceId},
                          {"Command", step.command},
                          {"Modifier", step.hold ? "Hold" : "Press"}};
        if (step.durationMs > 0) {
            out.parameters.emplace_back("Duration", std::to_string(step.durationMs));
        }
        break;
    case StateStep::Kind::Delay:
        out.operation = "SendDelay";
        out.parameters = {{"DeviceId", deviceId}, {"Delay", std::to_string(std::max(0, step.delayMs))}};
        break;
    case StateStep::Kind::SetValue:
        out.operation = "SetValue";
        out.parameters = {{"DeviceId", deviceId}, {"State", step.state}, {"Value", step.value}};
        break;
    case StateStep::Kind::Other:
        out = step.modelStep; // незнакомая операция остаётся такой, какой была
        break;
    }
    return out;
}

/// Состояние устройства по имени; пусто — состояния нет.
const model::DeviceState* stateOf(const model::Device& device, const std::string& id) {
    for (const auto& state : device.states) {
        if (state.id == id) {
            return &state;
        }
    }
    return nullptr;
}

/// Группа действий состояния по имени; пусто — группы нет.
const model::StateActionGroup* groupOf(const model::DeviceState& state, const std::string& name) {
    for (const auto& group : state.groups) {
        if (group.name == name) {
            return &group;
        }
    }
    return nullptr;
}

/// Элемент группы: SetAction с именем или NextAction/PrevAction; пусто — элемента нет.
const model::StateAction* elementOf(const model::StateActionGroup& group, const std::string& kind,
                                    const std::string& value) {
    for (const auto& action : group.actions) {
        if (action.kind == kind && action.value == value) {
            return &action;
        }
    }
    return nullptr;
}

/// Состояние на месте прежнего (или в нужном месте списка состояний).
model::DeviceState& upsertState(model::Device& device, const std::string& id) {
    for (auto& state : device.states) {
        if (state.id == id) {
            return state;
        }
    }
    model::DeviceState created;
    created.id = id;
    auto power = std::ranges::find_if(device.states,
                                      [](const model::DeviceState& item) { return item.id == kPower; });
    if (id == kPower) {
        return *device.states.insert(device.states.begin(), std::move(created)); // питание — первым, как у Logitech
    }
    if (power != device.states.end()) {
        return *device.states.insert(power + 1, std::move(created));
    }
    return *device.states.insert(device.states.end(), std::move(created));
}

void removeState(model::Device& device, const std::string& id) {
    std::erase_if(device.states, [&id](const model::DeviceState& state) { return state.id == id; });
}

/// Группа действий; создаётся, если её нет.
model::StateActionGroup& upsertGroup(model::DeviceState& state, const std::string& name) {
    for (auto& group : state.groups) {
        if (group.name == name) {
            return group;
        }
    }
    state.groups.push_back(model::StateActionGroup{name, {}});
    return state.groups.back();
}

/// Элемент группы; создаётся, если его нет.
model::StateAction& upsertElement(model::StateActionGroup& group, const std::string& kind,
                                  const std::string& value) {
    for (auto& action : group.actions) {
        if (action.kind == kind && action.value == value) {
            return action;
        }
    }
    group.actions.push_back(model::StateAction{kind, value, {}});
    return group.actions.back();
}

/// Шаги состояния: записываются как новый элемент (прежние содержимое заменяется).
void writeElement(model::StateAction& element, const std::string& deviceId, const StateSequence& steps) {
    element.steps.clear();
    for (const StateStep& step : steps) {
        element.steps.push_back(stepToModel(step, deviceId));
    }
}

/// «Выключить всё» больше не выключает устройство (питание — вручную).
void disablePowerOff(model::RemoteConfig& config, model::Device& device, const std::string& deviceId) {
    setModelProperty(device, "ManualPower", "true");
    for (auto& activity : config.activities) {
        if (!activity.isPowerOff()) {
            continue;
        }
        std::erase_if(activity.steps, [&](const model::ActionStep& step) {
            return step.operation == "SetValue" && modelParameter(step, "DeviceId") == deviceId &&
                   modelParameter(step, "State") == kPower;
        });
    }
}

/// «Выключить всё» уже выключает устройство.
bool powerOffHas(const model::RemoteConfig& config, const std::string& deviceId) {
    for (const auto& activity : config.activities) {
        if (!activity.isPowerOff()) {
            continue;
        }
        for (const auto& step : activity.steps) {
            if (step.operation == "SetValue" && modelParameter(step, "DeviceId") == deviceId &&
                modelParameter(step, "State") == kPower) {
                return true;
            }
        }
    }
    return false;
}

/// Проверяет шаги: команды — у устройства, паузы — неотрицательные.
Result<void> checkSequence(const model::Device& device, const StateSequence& steps,
                           const std::string& where) {
    if (steps.empty()) {
        return makeError(ErrorCode::Format, "no steps for “%1”", {where});
    }
    for (const StateStep& step : steps) {
        if (step.kind == StateStep::Kind::Command && device.findCommand(step.command) == nullptr) {
            return makeError(ErrorCode::NotFound,
                             "“%1” uses the command “%2”, which the device does not have",
                             {where, step.command});
        }
    }
    return {};
}

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

} // namespace

Result<DeviceStates> ConfigDocument::deviceStates(const std::string& deviceId) const {
    const model::Device* device = impl_->model.findDevice(deviceId);
    if (device == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    DeviceStates states;
    if (const model::DeviceState* power = stateOf(*device, kPower)) {
        states.power.delayMs = power->delayMs.value_or(0);
        if (const auto* discrete = groupOf(*power, "DiscreteActions")) {
            states.power.mode = PowerSetup::Mode::Discrete;
            if (const auto* off = elementOf(*discrete, "SetAction", "Off")) {
                states.power.off = sequenceOf(off->steps);
            }
            if (const auto* on = elementOf(*discrete, "SetAction", "On")) {
                states.power.on = sequenceOf(on->steps);
            }
        } else if (const auto* relative = groupOf(*power, "RelativeActions")) {
            states.power.mode = PowerSetup::Mode::Toggle;
            if (const auto* next = elementOf(*relative, "NextAction", {})) {
                states.power.toggle = sequenceOf(next->steps);
            }
        }
    }
    if (const model::DeviceState* input = stateOf(*device, kInput)) {
        states.input.delayMs = input->delayMs.value_or(0);
        const auto* discrete = groupOf(*input, "DiscreteActions");
        states.input.mode = discrete != nullptr ? InputSetup::Mode::Discrete : InputSetup::Mode::Cycle;
        for (const auto& value : input->values) {
            InputSetup::Input item;
            item.name = value;
            if (discrete != nullptr) {
                if (const auto* set = elementOf(*discrete, "SetAction", value)) {
                    item.select = sequenceOf(set->steps);
                }
            }
            states.input.inputs.push_back(std::move(item));
        }
        if (discrete == nullptr) {
            if (const auto* relative = groupOf(*input, "RelativeActions")) {
                if (const auto* next = elementOf(*relative, "NextAction", {})) {
                    states.input.next = sequenceOf(next->steps);
                }
                if (const auto* prev = elementOf(*relative, "PrevAction", {})) {
                    states.input.prev = sequenceOf(prev->steps);
                }
            }
        }
    }
    return states;
}

Result<void> ConfigDocument::setDeviceStates(const std::string& deviceId,
                                             const DeviceStates& states) {
    const model::Device* device = impl_->model.findDevice(deviceId);
    if (device == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    // Проверка — до правки: при ошибке документ не меняется.
    const PowerSetup& power = states.power;
    if (power.mode == PowerSetup::Mode::Discrete) {
        if (auto checked = checkSequence(*device, power.on, "On"); !checked) {
            return checked;
        }
        if (auto checked = checkSequence(*device, power.off, "Off"); !checked) {
            return checked;
        }
    } else if (power.mode == PowerSetup::Mode::Toggle) {
        if (auto checked = checkSequence(*device, power.toggle, "Power"); !checked) {
            return checked;
        }
    }
    const InputSetup& input = states.input;
    if (input.mode != InputSetup::Mode::None) {
        if (input.inputs.empty()) {
            return makeError(ErrorCode::Format, "no inputs");
        }
        std::set<std::string> names;
        for (const auto& item : input.inputs) {
            if (item.name.empty()) {
                return makeError(ErrorCode::Format, "an input has no name");
            }
            if (!names.insert(item.name).second) {
                return makeError(ErrorCode::Format, "two inputs are called “%1”", {item.name});
            }
            if (input.mode == InputSetup::Mode::Discrete) {
                if (auto checked = checkSequence(*device, item.select, item.name); !checked) {
                    return checked;
                }
            }
        }
        if (input.mode == InputSetup::Mode::Cycle) {
            if (auto checked = checkSequence(*device, input.next, "Next input"); !checked) {
                return checked;
            }
            if (!input.prev.empty()) {
                if (auto checked = checkSequence(*device, input.prev, "Previous input"); !checked) {
                    return checked;
                }
            }
        }
    }

    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Device* current = updated.findDevice(deviceId);
        if (current == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }

        // --- Питание ---
        if (power.mode == PowerSetup::Mode::Manual) {
            removeState(*current, kPower);
            disablePowerOff(updated, *current, deviceId);
        } else {
            model::DeviceState& state = upsertState(*current, kPower);
            state.values = {"Off", "On"};
            state.groups.clear();
            state.delayMs = std::max(0, power.delayMs);
            if (power.mode == PowerSetup::Mode::Discrete) {
                auto& discrete = upsertGroup(state, "DiscreteActions");
                writeElement(upsertElement(discrete, "SetAction", "Off"), deviceId, power.off);
                writeElement(upsertElement(discrete, "SetAction", "On"), deviceId, power.on);
            } else {
                auto& relative = upsertGroup(state, "RelativeActions");
                writeElement(upsertElement(relative, "NextAction", {}), deviceId, power.toggle);
            }
            if (powerOffHas(updated, deviceId)) {
                setModelProperty(*current, "ManualPower", "false");
            } else {
                enablePowerOff(updated, *current, deviceId);
            }
        }

        // --- Входы ---
        if (input.mode == InputSetup::Mode::None) {
            removeState(*current, kInput);
        } else {
            model::DeviceState& state = upsertState(*current, kInput);
            state.values.clear();
            for (const auto& item : input.inputs) {
                state.values.push_back(item.name);
            }
            state.groups.clear();
            state.delayMs = std::max(0, input.delayMs);
            if (input.mode == InputSetup::Mode::Discrete) {
                auto& discrete = upsertGroup(state, "DiscreteActions");
                for (const auto& item : input.inputs) {
                    writeElement(upsertElement(discrete, "SetAction", item.name), deviceId, item.select);
                }
            } else {
                auto& relative = upsertGroup(state, "RelativeActions");
                writeElement(upsertElement(relative, "NextAction", {}), deviceId, input.next);
                if (!input.prev.empty()) {
                    writeElement(upsertElement(relative, "PrevAction", {}), deviceId, input.prev);
                }
            }
        }

        // powerControlled и inputs — производные от состояний, как их считает разбор файла.
        syncDeviceFields(*current);
        return {};
    });
}

DeviceStates guessDeviceStates(const std::vector<std::string>& commands,
                               const std::string& deviceType) {
    std::map<std::string, std::string> byLower; // имя в нижнем регистре → как есть
    for (const auto& command : commands) {
        byLower.emplace(lower(command), command);
    }
    auto find = [&byLower](std::initializer_list<const char*> names) -> std::string {
        for (const char* name : names) {
            if (const auto it = byLower.find(name); it != byLower.end()) {
                return it->second;
            }
        }
        return {};
    };
    // Список «медленных» типов — знание формата UserXml (arch 11/15; собрано на 900), а не модели
    // (U7). Документ другого формата называет тип своими словами, и в импорте типа нет
    // («Unknown»): здесь ничего не утверждается.
    const bool slow = deviceType == "Television" || deviceType == "Projector" ||
                      deviceType == "TvDvd" || deviceType == "TvDvdVcr" || deviceType == "TvHdd" ||
                      deviceType == "TvVcr";

    DeviceStates states;
    const std::string on = find({"poweron", "power on", "on"});
    const std::string off = find({"poweroff", "power off", "off"});
    const std::string toggle = find({"powertoggle", "power", "power toggle", "standby"});
    if (!on.empty() && !off.empty()) {
        states.power.mode = PowerSetup::Mode::Discrete;
        states.power.on = {StateStep::press(on)};
        states.power.off = {StateStep::press(off)};
    } else if (!toggle.empty()) {
        states.power.mode = PowerSetup::Mode::Toggle;
        states.power.toggle = {StateStep::press(toggle)};
    }
    if (states.power.mode != PowerSetup::Mode::Manual) {
        states.power.delayMs = slow ? 8000 : 3000;
    }

    // Входы: «InputHdmi1» → вход «HDMI1» (имя — то, что после «Input», заглавными).
    for (const auto& command : commands) {
        const std::string low = lower(command);
        if (low.size() <= 5 || !low.starts_with("input")) {
            continue;
        }
        const std::string rest = command.substr(5);
        const std::string restLow = low.substr(5);
        if (restLow == "next" || restLow == "prev" || restLow == "previous" ||
            restLow == "toggle" || restLow == "select" || restLow == "up" || restLow == "down") {
            continue;
        }
        std::string name;
        for (const char c : rest) {
            if (c != ' ' && c != '_' && c != '-') {
                name += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            }
        }
        if (!name.empty()) {
            states.input.inputs.push_back({name, {StateStep::press(command)}});
        }
    }
    if (!states.input.inputs.empty()) {
        states.input.mode = InputSetup::Mode::Discrete;
    } else if (const std::string next =
                   find({"inputnext", "input", "source", "inputselect", "input toggle"});
               !next.empty()) {
        states.input.mode = InputSetup::Mode::Cycle;
        states.input.next = {StateStep::press(next)};
        const std::string prev = find({"inputprev", "inputprevious"});
        if (!prev.empty()) {
            states.input.prev = {StateStep::press(prev)};
        }
        states.input.inputs = {{"Input 1", {}}, {"Input 2", {}}};
    }
    return states;
}

} // namespace harmony
