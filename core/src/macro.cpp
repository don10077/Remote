/**
 * @file macro.cpp
 * @brief Преобразование между действиями конфигурации и шагами с устройством.
 */

#include "harmony/core/macro.h"

#include <algorithm>
#include <charconv>
#include <string>
#include <utility>

namespace harmony {

namespace {

/// Параметр операции по имени; пусто — параметра нет.
std::string parameter(const model::ActionStep& step, const char* name) {
    for (const auto& [key, value] : step.parameters) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

int number(const std::string& text) {
    int value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    return ec == std::errc{} && end == text.data() + text.size() ? std::max(0, value) : 0;
}

} // namespace

Macro macroOf(const std::vector<model::ActionStep>& steps) {
    Macro out;
    out.reserve(steps.size());
    for (const auto& action : steps) {
        MacroStep item;
        item.deviceId = parameter(action, "DeviceId");
        StateStep& step = item.step;
        if (action.operation == "SendCommand") {
            step.kind = StateStep::Kind::Command;
            step.command = parameter(action, "Command");
            step.hold = parameter(action, "Modifier") == "Hold";
            step.durationMs = number(parameter(action, "Duration"));
        } else if (action.operation == "SendDelay") {
            step.kind = StateStep::Kind::Delay;
            step.delayMs = number(parameter(action, "Delay"));
        } else if (action.operation == "SetValue") {
            step.kind = StateStep::Kind::SetValue;
            step.state = parameter(action, "State");
            step.value = parameter(action, "Value");
        } else {
            step.kind = StateStep::Kind::Other;
            step.modelStep = action;
        }
        out.push_back(std::move(item));
    }
    return out;
}

std::vector<model::ActionStep> actionStepsOf(const Macro& steps) {
    std::vector<model::ActionStep> out;
    out.reserve(steps.size());
    for (const MacroStep& item : steps) {
        const StateStep& step = item.step;
        if (step.kind == StateStep::Kind::Other) {
            out.push_back(step.modelStep); // незнакомая операция остаётся такой, какой была
            continue;
        }
        model::ActionStep action;
        action.target = "Device";
        switch (step.kind) {
        case StateStep::Kind::Command:
            action.operation = "SendCommand";
            action.parameters = {{"DeviceId", item.deviceId},
                                 {"Command", step.command},
                                 {"Modifier", step.hold ? "Hold" : "Press"}};
            if (step.durationMs > 0) {
                action.parameters.emplace_back("Duration", std::to_string(step.durationMs));
            }
            break;
        case StateStep::Kind::Delay:
            action.operation = "SendDelay";
            action.parameters = {{"DeviceId", item.deviceId},
                                 {"Delay", std::to_string(std::max(0, step.delayMs))}};
            break;
        case StateStep::Kind::SetValue:
            action.operation = "SetValue";
            action.parameters = {{"DeviceId", item.deviceId},
                                 {"State", step.state},
                                 {"Value", step.value}};
            break;
        case StateStep::Kind::Other:
            break;
        }
        out.push_back(std::move(action));
    }
    return out;
}

} // namespace harmony
