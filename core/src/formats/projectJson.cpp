/**
 * @file projectJson.cpp
 * @brief Модель конфигурации ↔ JSON-объект проекта: см. projectJson.h.
 */

#include "harmony/core/formats/projectJson.h"

#include <nlohmann/json.hpp>

#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

namespace harmony::formats {

namespace {

using Json = nlohmann::json;
using model::ActionStep;
using model::Activity;
using model::ActivityRole;
using model::Button;
using model::Command;
using model::ControlGroup;
using model::Device;
using model::DeviceState;
using model::DocumentController;
using model::DocumentUser;
using model::NumericKey;
using model::NumericKeyboard;
using model::Property;
using model::RemoteConfig;
using model::SequenceRef;
using model::StateAction;
using model::StateActionGroup;

/// Член объекта или nullptr; не бросает исключений.
const Json* member(const Json& object, const char* key) {
    if (!object.is_object()) return nullptr;
    const auto found = object.find(key);
    return found == object.end() ? nullptr : &*found;
}

/// Массив по ключу; нет поля или это не массив — пустой массив.
Json arrayOf(const Json& object, const char* key) {
    const Json* value = member(object, key);
    return value != nullptr && value->is_array() ? *value : Json::array();
}

Json propertyJson(const Property& property) {
    return Json{{"name", property.first}, {"value", property.second}};
}

Json propertiesJson(const std::vector<Property>& properties) {
    Json array = Json::array();
    for (const auto& property : properties) {
        array.push_back(propertyJson(property));
    }
    return array;
}

std::vector<Property> propertiesOf(const Json& json) {
    std::vector<Property> properties;
    for (const auto& item : arrayOf(json, "properties")) {
        properties.emplace_back(item.at("name").get<std::string>(), item.at("value").get<std::string>());
    }
    return properties;
}

Json stepJson(const ActionStep& step) {
    Json parameters = Json::array();
    for (const auto& [name, value] : step.parameters) {
        parameters.push_back(Json{{"name", name}, {"value", value}});
    }
    return Json{{"target", step.target}, {"operation", step.operation}, {"parameters", parameters}};
}

ActionStep stepOf(const Json& json) {
    ActionStep step;
    step.target = json.value("target", std::string());
    step.operation = json.value("operation", std::string());
    for (const auto& parameter : arrayOf(json, "parameters")) {
        step.parameters.emplace_back(parameter.at("name").get<std::string>(),
                                     parameter.at("value").get<std::string>());
    }
    return step;
}

Json buttonJson(const Button& button) {
    return Json{{"name", button.name},         {"label", button.label},
                {"icon", button.icon},         {"position", button.position},
                {"actionId", button.actionId}};
}

Button buttonOf(const Json& json) {
    Button button;
    button.name = json.value("name", std::string());
    button.label = json.value("label", std::string());
    button.icon = json.value("icon", std::string());
    button.position = json.value("position", 0);
    button.actionId = json.value("actionId", std::string());
    return button;
}

Json groupsJson(const std::vector<ControlGroup>& groups) {
    Json array = Json::array();
    for (const auto& group : groups) {
        Json buttons = Json::array();
        for (const auto& button : group.buttons) {
            buttons.push_back(buttonJson(button));
        }
        array.push_back(Json{{"name", group.name}, {"buttons", buttons}});
    }
    return array;
}

std::vector<ControlGroup> groupsOf(const Json& json) {
    std::vector<ControlGroup> groups;
    for (const auto& item : arrayOf(json, "controlGroups")) {
        ControlGroup group;
        group.name = item.value("name", std::string());
        for (const auto& button : arrayOf(item, "buttons")) {
            group.buttons.push_back(buttonOf(button));
        }
        groups.push_back(std::move(group));
    }
    return groups;
}

Json stateActionJson(const StateAction& action) {
    Json steps = Json::array();
    for (const auto& step : action.steps) {
        steps.push_back(stepJson(step));
    }
    return Json{{"kind", action.kind}, {"value", action.value}, {"steps", steps}};
}

StateAction stateActionOf(const Json& json) {
    StateAction action;
    action.kind = json.value("kind", std::string());
    action.value = json.value("value", std::string());
    for (const auto& step : arrayOf(json, "steps")) {
        action.steps.push_back(stepOf(step));
    }
    return action;
}

Json stateJson(const DeviceState& state) {
    Json groups = Json::array();
    for (const auto& group : state.groups) {
        Json actions = Json::array();
        for (const auto& action : group.actions) {
            actions.push_back(stateActionJson(action));
        }
        groups.push_back(Json{{"name", group.name}, {"actions", actions}});
    }
    Json json{{"id", state.id}, {"values", state.values}, {"groups", groups}};
    if (state.delayMs) {
        json["delayMs"] = *state.delayMs;
    }
    return json;
}

DeviceState stateOf(const Json& json) {
    DeviceState state;
    state.id = json.value("id", std::string());
    state.values = json.value("values", std::vector<std::string>{});
    if (const Json* delay = member(json, "delayMs"); delay != nullptr && delay->is_number_integer()) {
        state.delayMs = delay->get<int>();
    }
    for (const auto& group : arrayOf(json, "groups")) {
        StateActionGroup item;
        item.name = group.value("name", std::string());
        for (const auto& action : arrayOf(group, "actions")) {
            item.actions.push_back(stateActionOf(action));
        }
        state.groups.push_back(std::move(item));
    }
    return state;
}

Json numericJson(const NumericKeyboard& numeric) {
    Json keys = Json::array();
    for (const auto& [section, key] : numeric.keys) {
        keys.push_back(Json{{"section", section}, {"value", key.value}, {"step", stepJson(key.step)}});
    }
    return Json{{"fixedDigits", numeric.fixedDigits}, {"sections", numeric.sections}, {"keys", keys}};
}

NumericKeyboard numericOf(const Json& json) {
    NumericKeyboard numeric;
    numeric.fixedDigits = json.value("fixedDigits", 0);
    numeric.sections = json.value("sections", std::vector<std::string>{});
    for (const auto& item : arrayOf(json, "keys")) {
        NumericKey key;
        key.value = item.value("value", 0);
        if (const Json* step = member(item, "step")) {
            key.step = stepOf(*step);
        }
        numeric.keys.emplace_back(item.value("section", std::string()), std::move(key));
    }
    return numeric;
}

/// Имя канала доставки в JSON; совпадает с именами формата.
std::string_view transportName(model::Transport transport) {
    switch (transport) {
    case model::Transport::Ir: return "ir";
    case model::Transport::Bluetooth: return "bluetooth";
    case model::Transport::Network: return "network";
    case model::Transport::HomeAssistant: return "homeAssistant";
    case model::Transport::Unknown: return "unknown";
    }
    return "unknown";
}

model::Transport transportOf(const std::string& name) {
    if (name == "ir") return model::Transport::Ir;
    if (name == "bluetooth") return model::Transport::Bluetooth;
    if (name == "network") return model::Transport::Network;
    if (name == "homeAssistant") return model::Transport::HomeAssistant;
    if (name == "unknown") return model::Transport::Unknown;
    throw std::runtime_error("unknown command transport: " + name);
}

Json sequenceJson(const SequenceRef& sequence) {
    return Json{{"device", sequence.device}, {"sequence", sequence.sequence}};
}

SequenceRef sequenceOf(const Json& json) {
    return SequenceRef{.device = json.value("device", 0), .sequence = json.value("sequence", 0)};
}

Json commandJson(const Command& command) {
    Json json{{"name", command.name},
              {"transport", std::string(transportName(command.transport))},
              {"protocol", command.protocol},
              {"code", command.code},
              {"protocolName", command.protocolName},
              {"native", command.native},
              {"fromDatabase", command.fromDatabase},
              {"controllerId", command.controllerId}};
    if (command.press) {
        json["press"] = sequenceJson(*command.press);
    }
    if (command.hold) {
        json["hold"] = sequenceJson(*command.hold);
    }
    if (!command.disabledFor.empty()) {
        json["disabledFor"] = command.disabledFor;
    }
    return json;
}

Command commandOf(const Json& json) {
    Command command;
    command.name = json.value("name", std::string());
    command.transport = transportOf(json.value("transport", std::string("ir")));
    command.protocol = json.value("protocol", 0);
    command.code = json.value("code", std::string());
    command.protocolName = json.value("protocolName", std::string());
    command.native = json.value("native", std::string());
    command.fromDatabase = json.value("fromDatabase", false);
    command.controllerId = json.value("controllerId", 0);
    if (const Json* press = member(json, "press"); press != nullptr && press->is_object()) {
        command.press = sequenceOf(*press);
    }
    if (const Json* hold = member(json, "hold"); hold != nullptr && hold->is_object()) {
        command.hold = sequenceOf(*hold);
    }
    if (const Json* disabled = member(json, "disabledFor");
        disabled != nullptr && disabled->is_array()) {
        for (const Json& item : *disabled) {
            if (item.is_string()) {
                command.disabledFor.push_back(item.get<std::string>());
            }
        }
    }
    return command;
}

Json deviceJson(const Device& device) {
    Json commands = Json::array();
    for (const auto& command : device.commands) {
        commands.push_back(commandJson(command));
    }
    Json states = Json::array();
    for (const auto& state : device.states) {
        states.push_back(stateJson(state));
    }
    Json json{{"id", device.id},
              {"type", device.type},
              {"manufacturer", device.manufacturer},
              {"model", device.model},
              {"label", device.label},
              {"properties", propertiesJson(device.properties)},
              {"timing", propertiesJson(device.timing)},
              {"powerControlled", device.powerControlled},
              {"notSent", device.notSent},
              {"hasChannelList", device.hasChannelList},
              {"controlGroups", groupsJson(device.controlGroups)},
              {"states", states},
              {"inputs", device.inputs},
              {"commands", commands}};
    if (device.controllerId) {
        json["controllerId"] = *device.controllerId;
    }
    if (device.numeric) {
        json["numeric"] = numericJson(*device.numeric);
    }
    return json;
}

Device deviceOf(const Json& json) {
    Device device;
    device.id = json.value("id", std::string());
    device.type = json.value("type", std::string());
    device.manufacturer = json.value("manufacturer", std::string());
    device.model = json.value("model", std::string());
    device.label = json.value("label", std::string());
    device.properties = propertiesOf(json);
    if (const Json* timing = member(json, "timing"); timing != nullptr && timing->is_array()) {
        device.timing.clear();
        for (const auto& item : *timing) {
            device.timing.emplace_back(item.at("name").get<std::string>(), item.at("value").get<std::string>());
        }
    }
    device.powerControlled = json.value("powerControlled", false);
    device.notSent = json.value("notSent", false);
    device.hasChannelList = json.value("hasChannelList", false);
    device.controlGroups = groupsOf(json);
    for (const auto& item : arrayOf(json, "states")) {
        device.states.push_back(stateOf(item));
    }
    device.inputs = json.value("inputs", std::vector<std::string>{});
    if (const Json* controller = member(json, "controllerId"); controller != nullptr && controller->is_number_integer()) {
        device.controllerId = controller->get<int>();
    }
    if (const Json* numeric = member(json, "numeric"); numeric != nullptr && numeric->is_object()) {
        device.numeric = numericOf(*numeric);
    }
    for (const auto& item : arrayOf(json, "commands")) {
        device.commands.push_back(commandOf(item));
    }
    return device;
}

Json roleJson(const ActivityRole& role) {
    return Json{{"name", role.name}, {"deviceId", role.deviceId}, {"presentation", role.presentation}};
}

ActivityRole roleOf(const Json& json) {
    return ActivityRole{.name = json.value("name", std::string()),
                        .deviceId = json.value("deviceId", std::string()),
                        .presentation = json.value("presentation", false)};
}

Json activityJson(const Activity& activity) {
    Json steps = Json::array();
    for (const auto& step : activity.steps) {
        steps.push_back(stepJson(step));
    }
    Json inputs = Json::array();
    for (const auto& [deviceId, input] : activity.inputs) {
        inputs.push_back(Json{{"deviceId", deviceId}, {"input", input}});
    }
    Json roles = Json::array();
    for (const auto& role : activity.roles) {
        roles.push_back(roleJson(role));
    }
    return Json{{"id", activity.id},
                {"type", activity.type},
                {"label", activity.label},
                {"properties", propertiesJson(activity.properties)},
                {"notSent", activity.notSent},
                {"hasChannelList", activity.hasChannelList},
                {"controlGroups", groupsJson(activity.controlGroups)},
                {"steps", steps},
                {"inputs", inputs},
                {"powerOn", activity.powerOn},
                {"powerOff", activity.powerOff},
                {"roles", roles}};
}

Activity activityOf(const Json& json) {
    Activity activity;
    activity.id = json.value("id", std::string());
    activity.type = json.value("type", std::string());
    activity.label = json.value("label", std::string());
    activity.properties = propertiesOf(json);
    activity.notSent = json.value("notSent", false);
    activity.hasChannelList = json.value("hasChannelList", false);
    activity.controlGroups = groupsOf(json);
    for (const auto& step : arrayOf(json, "steps")) {
        activity.steps.push_back(stepOf(step));
    }
    for (const auto& input : arrayOf(json, "inputs")) {
        activity.inputs.emplace_back(input.at("deviceId").get<std::string>(),
                                     input.at("input").get<std::string>());
    }
    activity.powerOn = json.value("powerOn", std::vector<std::string>{});
    activity.powerOff = json.value("powerOff", std::vector<std::string>{});
    for (const auto& role : arrayOf(json, "roles")) {
        activity.roles.push_back(roleOf(role));
    }
    return activity;
}

    Json userJson(const DocumentUser& user) {
        return Json{{"id", user.id},
                    {"properties", propertiesJson(user.properties)},
                    {"firstName", user.firstName},
                    {"lastName", user.lastName},
                    {"presentation", user.presentation}};
    }

    DocumentUser userOf(const Json& json) {
        DocumentUser user;
        user.id = json.value("id", std::string());
        user.properties = propertiesOf(json);
        user.firstName = json.value("firstName", std::string());
        user.lastName = json.value("lastName", std::string());
        user.presentation = json.value("presentation", false);
        return user;
    }

Json controllerJson(const DocumentController& controller) {
    return Json{{"id", controller.id},
                {"type", controller.type},
                {"manufacturer", controller.manufacturer},
                {"model", controller.model},
                {"properties", propertiesJson(controller.properties)},
                {"label", controller.label}};
}

DocumentController controllerOf(const Json& json) {
    DocumentController controller;
    controller.id = json.value("id", std::string());
    controller.type = json.value("type", std::string());
    controller.manufacturer = json.value("manufacturer", std::string());
    controller.model = json.value("model", std::string());
    controller.properties = propertiesOf(json);
    controller.label = json.value("label", std::string());
    return controller;
}

Json configJson(const RemoteConfig& config) {
    Json controllers = Json::array();
    for (const auto& controller : config.controllers) {
        controllers.push_back(controllerJson(controller));
    }
    Json devices = Json::array();
    for (const auto& device : config.devices) {
        devices.push_back(deviceJson(device));
    }
    Json activities = Json::array();
    for (const auto& activity : config.activities) {
        activities.push_back(activityJson(activity));
    }
    Json json{{"properties", propertiesJson(config.properties)},
              {"user", userJson(config.user)},
              {"controllers", controllers},
              {"devices", devices},
              {"activities", activities}};
    if (config.protocolsHash) {
        json["protocolsHash"] = *config.protocolsHash;
    }
    if (!config.sourceFormat.empty()) {
        json["sourceFormat"] = config.sourceFormat;
    }
    return json;
}

RemoteConfig configOf(const Json& json) {
    RemoteConfig config;
    config.properties = propertiesOf(json);
    if (const Json* user = member(json, "user"); user != nullptr && user->is_object()) {
        config.user = userOf(*user);
    }
    for (const auto& item : arrayOf(json, "controllers")) {
        config.controllers.push_back(controllerOf(item));
    }
    if (const Json* hash = member(json, "protocolsHash"); hash != nullptr && hash->is_string()) {
        config.protocolsHash = hash->get<std::string>();
    }
    if (const Json* format = member(json, "sourceFormat"); format != nullptr && format->is_string()) {
        config.sourceFormat = format->get<std::string>();
    }
    for (const auto& item : arrayOf(json, "devices")) {
        config.devices.push_back(deviceOf(item));
    }
    for (const auto& item : arrayOf(json, "activities")) {
        config.activities.push_back(activityOf(item));
    }
    return config;
}

} // namespace

std::string writeProjectConfig(const RemoteConfig& config) {
    // Строки из файлов пульта могут оказаться не UTF-8: заменяем, а не бросаем исключение.
    return configJson(config).dump(2, ' ', false, Json::error_handler_t::replace);
}

Result<RemoteConfig> parseProjectConfig(std::string_view json) {
    const Json root = Json::parse(json.begin(), json.end(), nullptr, false);
    if (root.is_discarded() || !root.is_object()) {
        return makeError(ErrorCode::Format, "the project config is not a JSON object");
    }
    try {
        return configOf(root);
    } catch (const std::exception& error) {
        return makeError(ErrorCode::Format, "invalid project config: %1", {error.what()});
    }
}

} // namespace harmony::formats
