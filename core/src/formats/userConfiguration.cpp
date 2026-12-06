/**
 * @file userConfiguration.cpp
 * @brief Разбор UserConfiguration.xml в модель конфигурации (pugixml).
 */

#include "harmony/core/formats/userConfiguration.h"

#include "../xmlDom.h"

#include <pugixml.hpp>

#include <algorithm>
#include <charconv>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>

namespace harmony::formats {

namespace {

using model::Activity;
using model::ActivityRole;
using model::ActionStep;
using model::Button;
using model::Command;
using model::ControlGroup;
using model::Device;
using model::DeviceState;
using model::DocumentController;
using model::NumericKey;
using model::NumericKeyboard;
using model::RemoteConfig;
using model::StateAction;
using model::StateActionGroup;

/// Текст дочернего элемента @p name или пустая строка, если элемента нет.
std::string childText(const pugi::xml_node& node, const char* name) {
    return node.child(name).text().get();
}

/**
 * @brief Разбирает целое число из текста элемента.
 * @return Число; 0 для пустого текста; std::nullopt, если текст не число.
 */
std::optional<int> parseInt(std::string_view text) {
    if (text.empty()) {
        return 0;
    }
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

/// Переводит смещение в тексте в номер строки (с 1) — для понятных сообщений об ошибках.
std::size_t lineAt(std::string_view text, std::ptrdiff_t offset) {
    const auto clamped = std::clamp<std::ptrdiff_t>(offset, 0, static_cast<std::ptrdiff_t>(text.size()));
    return 1 + static_cast<std::size_t>(std::count(text.begin(), text.begin() + clamped, '\n'));
}

/// Путь в UTF-8 для сообщений об ошибках (на Windows path::string() портит кириллицу).
std::string pathToUtf8(const std::filesystem::path& path) {
    const std::u8string utf8 = path.u8string();
    return {utf8.begin(), utf8.end()};
}

/**
 * @brief Разбирает ссылку Device Sequence (<DeviceIndex>, <SequenceIndex>).
 *
 * Пустой индекс — ошибка, а не ноль: у команды Device Sequence ссылка обязательна.
 * @param node Элемент <Press> или <Hold>.
 * @param hold true — <Hold> (для текста ошибки).
 * @return Ссылка; ErrorCode::Format — индекс пуст или не число.
 */
Result<model::SequenceRef> parseSequenceRef(const pugi::xml_node& node, const std::string& deviceId,
                                            const std::string& commandName, bool hold) {
    model::SequenceRef ref;
    const std::string deviceText = childText(node, "DeviceIndex");
    const std::optional<int> deviceIndex = deviceText.empty() ? std::nullopt : parseInt(deviceText);
    if (!deviceIndex) {
        return makeError(ErrorCode::Format,
                         hold ? "device %1: command “%2” has an invalid hold device index “%3”"
                              : "device %1: command “%2” has an invalid press device index “%3”",
                         {deviceId, commandName, deviceText});
    }
    const std::string sequenceText = childText(node, "SequenceIndex");
    const std::optional<int> sequenceIndex = sequenceText.empty() ? std::nullopt : parseInt(sequenceText);
    if (!sequenceIndex) {
        return makeError(ErrorCode::Format,
                         hold ? "device %1: command “%2” has an invalid hold sequence index “%3”"
                              : "device %1: command “%2” has an invalid press sequence index “%3”",
                         {deviceId, commandName, sequenceText});
    }
    ref.device = *deviceIndex;
    ref.sequence = *sequenceIndex;
    return ref;
}

/**
 * @brief Читает группы кнопок из элемента <Presentation>.
 * @param presentation Элемент <Presentation> устройства или активности.
 * @param isDevice Владелец — устройство (иначе активность); для сообщений об ошибках.
 * @param ownerId Идентификатор владельца.
 */
Result<std::vector<ControlGroup>> parseControlGroups(const pugi::xml_node& presentation,
                                                     bool isDevice, const std::string& ownerId) {
    std::vector<ControlGroup> groups;
    for (const pugi::xml_node groupNode : presentation.children("ControlGroup")) {
        ControlGroup group;
        group.name = groupNode.attribute("name").value();

        for (const pugi::xml_node buttonNode : groupNode.children("Button")) {
            Button button;
            button.name = buttonNode.attribute("name").value();
            button.label = childText(buttonNode, "Label");
            button.icon = childText(buttonNode, "Icon");
            button.actionId = childText(buttonNode, "ActionId");

            const std::string positionText = childText(buttonNode, "Position");
            const std::optional<int> position = parseInt(positionText);
            if (!position) {
                return makeError(ErrorCode::Format,
                                 isDevice ? "device %1: button “%2” has an invalid position “%3”"
                                          : "activity %1: button “%2” has an invalid position “%3”",
                                 {ownerId, button.label, positionText});
            }
            button.position = *position;
            group.buttons.push_back(std::move(button));
        }
        groups.push_back(std::move(group));
    }
    return groups;
}

/// Есть ли у элемента пометка «не отправлять на пульт».
bool markedNotSent(const pugi::xml_node& node) {
    for (const pugi::xml_node child : node.children()) {
        if (child.type() == pugi::node_comment && std::string_view(child.value()) == model::kNotSentMarker) {
            return true;
        }
    }
    return false;
}

/// Один <Action>: Target, Operation и параметры в порядке файла.
ActionStep parseAction(const pugi::xml_node& action) {
    ActionStep step;
    step.target = childText(action, "Target");
    const pugi::xml_node operation = action.child("Operation");
    step.operation = childText(operation, "Name");
    for (const pugi::xml_node parameter : operation.children("Parameter")) {
        step.parameters.emplace_back(parameter.attribute("name").value(), parameter.text().get());
    }
    return step;
}

/// Читает один элемент <Device>.
Result<Device> parseDevice(const pugi::xml_node& node) {
    Device device;
    device.id = childText(node, "Id");
    if (device.id.empty()) {
        return makeError(ErrorCode::Format, "device without an <Id>");
    }
    device.type = childText(node, "Type");
    device.manufacturer = childText(node, "Manufacturer");
    device.model = childText(node, "Model");
    device.notSent = markedNotSent(node);

    // <ControllerId> устройства есть не во всех семействах: у 900 его нет, у 1100 он есть.
    if (const std::string text = childText(node, "ControllerId"); !text.empty()) {
        const std::optional<int> controller = parseInt(text);
        if (!controller) {
            return makeError(ErrorCode::Format, "device %1 has an invalid controller id “%2”",
                             {device.id, text});
        }
        device.controllerId = *controller;
    }

    const pugi::xml_node presentation = node.child("Presentation");
    device.label = childText(presentation, "Label");
    device.hasChannelList = static_cast<bool>(presentation.child("ChannelList"));

    auto groups = parseControlGroups(presentation, true, device.id);
    if (!groups) {
        return std::unexpected(std::move(groups.error()));
    }
    device.controlGroups = std::move(*groups);

    // Свойства устройства — имя и значение, как они записаны в файле.
    for (const pugi::xml_node property : node.child("Properties").children("Property")) {
        device.properties.emplace_back(property.attribute("name").value(), property.text().get());
    }

    // Паузы — свойства блока <Commands>, а не устройства: их читает firmware,
    // когда считает время между нажатиями и повторами удержания.
    for (const pugi::xml_node property : node.child("Commands").child("Properties").children("Property")) {
        device.timing.emplace_back(property.attribute("name").value(), property.text().get());
    }

    // Состояния, которые пульт отслеживает: возможные значения и задержка в миллисекундах.
    for (const pugi::xml_node state : node.child("States").children("State")) {
        DeviceState parsed;
        parsed.id = childText(state, "Id");
        for (const pugi::xml_node value : state.children("Value")) {
            parsed.values.push_back(value.text().get());
        }
        if (const pugi::xml_node delay = state.child("Delay"); delay) {
            const std::string text = delay.text().get();
            const std::optional<int> ms = parseInt(text);
            if (!ms) {
                return makeError(ErrorCode::Format,
                                 "device %1: state “%2” has an invalid delay “%3”",
                                 {device.id, parsed.id, text});
            }
            parsed.delayMs = *ms;
        }
        // Группы действий состояния: DiscreteActions, RelativeActions, StartAction.
        for (const pugi::xml_node group : state.children()) {
            const std::string_view groupName = group.name();
            if (groupName == "Id" || groupName == "Value" || groupName == "Delay") {
                continue;
            }
            StateActionGroup actions;
            actions.name = groupName;
            for (const pugi::xml_node item : group.children()) {
                StateAction action;
                if (std::string_view(item.name()) == "Action") {
                    action.steps.push_back(parseAction(item));
                } else {
                    action.kind = item.name();
                    for (const pugi::xml_node child : item.children()) {
                        if (std::string_view(child.name()) == "Action") {
                            action.steps.push_back(parseAction(child));
                        } else if (std::string_view(child.name()) == "Name") {
                            action.value = child.text().get();
                        }
                    }
                }
                actions.actions.push_back(std::move(action));
            }
            parsed.groups.push_back(std::move(actions));
        }
        device.states.push_back(std::move(parsed));
    }

    // Цифровая клавиатура устройства: цифры остаются в порядке файла.
    if (const pugi::xml_node numeric = node.child("Numeric"); numeric) {
        NumericKeyboard keyboard;
        const std::string fixedText = childText(numeric, "FixedDigits");
        const std::optional<int> fixed = parseInt(fixedText);
        if (!fixed) {
            return makeError(ErrorCode::Format,
                             "device %1: <FixedDigits> has an invalid number “%2”",
                             {device.id, fixedText});
        }
        keyboard.fixedDigits = *fixed;
        for (const pugi::xml_node section : numeric.children()) {
            // <FixedDigits> — число, а не блок цифр.
            if (std::string_view(section.name()) == "FixedDigits") {
                continue;
            }
            keyboard.sections.push_back(section.name());
            for (const pugi::xml_node digit : section.children("Digit")) {
                const std::string valueText = digit.attribute("value").value();
                const std::optional<int> value = parseInt(valueText);
                if (!value) {
                    return makeError(ErrorCode::Format,
                                     "device %1: digit “%2” has an invalid value “%3”",
                                     {device.id, section.name(), valueText});
                }
                const ActionStep step = parseAction(digit.child("Action"));
                keyboard.keys.emplace_back(section.name(),
                                          NumericKey{.value = *value, .step = step});
            }
        }
        device.numeric = keyboard;
    }

    // Питание и текущий вход — из тех же состояний: их чтение не менялось.
    for (const auto& state : device.states) {
        if (state.id == "Power") {
            device.powerControlled = true;
        } else if (state.id == "Input") {
            for (const auto& value : state.values) {
                device.inputs.push_back(value);
            }
        }
    }

    for (const pugi::xml_node commandNode : node.child("Commands").children("Command")) {
        Command command;
        command.name = childText(commandNode, "Name");
        const pugi::xml_node data = commandNode.child("Data");
        command.code = childText(data, "Code");

        const std::string protocolText = childText(data, "Protocol");
        const std::optional<int> protocol = parseInt(protocolText);
        if (!protocol) {
            return makeError(ErrorCode::Format, "device %1: command “%2” has an invalid protocol “%3”", {device.id, command.name, protocolText});
        }
        command.protocol = *protocol;
        // Необязательные поля конфигураций, собранных из других форматов (хаб); у 900 их нет.
        const std::string transport = childText(commandNode, "Transport");
        if (transport == "Bluetooth") command.transport = model::Transport::Bluetooth;
        else if (transport == "Network") command.transport = model::Transport::Network;
        else if (transport == "HomeAssistant") command.transport = model::Transport::HomeAssistant;
        else if (transport == "Unknown") command.transport = model::Transport::Unknown;
        command.protocolName = childText(commandNode, "ProtocolName");
        command.native = childText(commandNode, "Native");
        command.fromDatabase = childText(commandNode, "CodeSource") == "Database";
        // Модели, для которых команда выключена владельцем: список через запятую.
        const std::string disabledFor = childText(commandNode, "DisabledFor");
        for (std::size_t pos = 0;;) {
            const std::size_t comma = disabledFor.find(',', pos);
            std::string item = disabledFor.substr(pos, comma == std::string::npos
                                                       ? std::string::npos
                                                       : comma - pos);
            const auto first = item.find_first_not_of(" \t");
            if (first != std::string::npos) {
                command.disabledFor.push_back(
                    item.substr(first, item.find_last_not_of(" \t") - first + 1));
            }
            if (comma == std::string::npos) {
                break;
            }
            pos = comma + 1;
        }

        // Device Sequence: команда ссылается на записанные последовательности SsIr.bin.
        const std::string controllerText = childText(data, "ControllerId");
        if (!controllerText.empty()) {
            const std::optional<int> controller = parseInt(controllerText);
            if (!controller) {
                return makeError(ErrorCode::Format, "device %1: command “%2” has an invalid controller id “%3”",
                                 {device.id, command.name, controllerText});
            }
            command.controllerId = *controller;
        }
        if (const pugi::xml_node press = data.child("Press")) {
            auto ref = parseSequenceRef(press, device.id, command.name, false);
            if (!ref) {
                return std::unexpected(std::move(ref.error()));
            }
            command.press = *ref;
        }
        if (const pugi::xml_node hold = data.child("Hold")) {
            auto ref = parseSequenceRef(hold, device.id, command.name, true);
            if (!ref) {
                return std::unexpected(std::move(ref.error()));
            }
            command.hold = *ref;
        }
        device.commands.push_back(std::move(command));
    }
    return device;
}

/// Читает один элемент <Activity>.
Result<Activity> parseActivity(const pugi::xml_node& node) {
    Activity activity;
    activity.id = childText(node, "Id");
    if (activity.id.empty()) {
        return makeError(ErrorCode::Format, "activity without an <Id>");
    }
    activity.type = childText(node, "Type");
    activity.notSent = markedNotSent(node);

    const pugi::xml_node presentation = node.child("Presentation");
    activity.label = childText(presentation, "Label");
    activity.hasChannelList = static_cast<bool>(presentation.child("ChannelList"));

    auto groups = parseControlGroups(presentation, false, activity.id);
    if (!groups) {
        return std::unexpected(std::move(groups.error()));
    }
    activity.controlGroups = std::move(*groups);

    // Свойства активности — имя и значение, как они записаны в файле.
    for (const pugi::xml_node property : node.child("Properties").children("Property")) {
        activity.properties.emplace_back(property.attribute("name").value(), property.text().get());
    }

    for (const pugi::xml_node roleNode : node.children("Role")) {
        ActivityRole role;
        role.name = childText(roleNode, "Name");
        role.deviceId = childText(roleNode, "DeviceId");
        role.presentation = static_cast<bool>(roleNode.child("Presentation"));
        activity.roles.push_back(std::move(role));
    }

    // Шаги запуска активности в порядке файла. Вход — это тот же шаг SetValue
    // с State=Input: он остаётся производным от шага, а не отдельной записью файла.
    for (const pugi::xml_node action : node.child("EnterActions").children("Action")) {
        const ActionStep step = parseAction(action);
        activity.steps.push_back(step);
        if (step.operation != "SetValue") {
            continue;
        }
        std::string deviceId;
        std::string state;
        std::string value;
        for (const auto& [name, parameter] : step.parameters) {
            if (name == "DeviceId") {
                deviceId = parameter;
            } else if (name == "State") {
                state = parameter;
            } else if (name == "Value") {
                value = parameter;
            }
        }
        if (state == "Input" && !deviceId.empty()) {
            activity.inputs.emplace_back(deviceId, value);
        }
    }

    const pugi::xml_node power = node.child("Power");
    for (const pugi::xml_node on : power.children("On")) {
        activity.powerOn.emplace_back(on.text().get());
    }
    for (const pugi::xml_node off : power.children("Off")) {
        activity.powerOff.emplace_back(off.text().get());
    }
    return activity;
}

} // namespace

Result<model::RemoteConfig> parseUserConfiguration(std::string_view xml) {
    pugi::xml_document document;
    const pugi::xml_parse_result parsed =
        document.load_buffer(xml.data(), xml.size(), pugi::parse_default | pugi::parse_comments, pugi::encoding_utf8);
    if (!parsed) {
        return makeError(ErrorCode::Format, "XML error on line %1: %2", {std::to_string(lineAt(xml, parsed.offset)), parsed.description()});
    }

    const pugi::xml_node root = document.child("Root");
    if (!root) {
        return makeError(ErrorCode::Format, "this is not UserConfiguration.xml: no <Root> element");
    }

    RemoteConfig config;

    for (const pugi::xml_node property : root.child("Properties").children("Property")) {
        config.properties.emplace_back(property.attribute("name").value(), property.text().get());
    }

    // Хеш протоколов в файле живёт дважды: свойством ProtocolCacheHash и <Protocols><Hash>.
    // Модель хранит его один раз — в поле protocolsHash; свойство при чтении убираем.
    if (const pugi::xml_node hash = root.child("Protocols").child("Hash"); hash && !hash.text().empty()) {
        config.protocolsHash = hash.text().get();
    }
    std::erase_if(config.properties, [&config](const auto& property) {
        if (property.first != "ProtocolCacheHash") {
            return false;
        }
        if (!config.protocolsHash && !property.second.empty()) {
            config.protocolsHash = property.second;
        }
        return true;
    });

    // Формат источника — решение читателя, не данные файла: свойство SourceFormat читается в
    // поле модели и в свойствах не остаётся (правило 8 — значение один раз).
    std::erase_if(config.properties, [&config](const auto& property) {
        if (property.first != kSourceFormatProperty) {
            return false;
        }
        if (config.sourceFormat.empty()) {
            config.sourceFormat = property.second;
        }
        return true;
    });

    if (const pugi::xml_node user = root.child("User"); user) {
        config.user.id = childText(user, "Id");
        for (const pugi::xml_node property : user.child("Properties").children("Property")) {
            config.user.properties.emplace_back(property.attribute("name").value(), property.text().get());
        }
        const pugi::xml_node presentation = user.child("Presentation");
        config.user.presentation = static_cast<bool>(presentation);
        config.user.firstName = childText(presentation, "FirstName");
        config.user.lastName = childText(presentation, "LastName");
    }

    for (const pugi::xml_node node : root.children("Controller")) {
        DocumentController controller;
        controller.id = childText(node, "Id");
        controller.type = childText(node, "Type");
        controller.manufacturer = childText(node, "Manufacturer");
        controller.model = childText(node, "Model");
        for (const pugi::xml_node property : node.child("Properties").children("Property")) {
            controller.properties.emplace_back(property.attribute("name").value(), property.text().get());
        }
        controller.label = childText(node.child("Presentation"), "Label");
        config.controllers.push_back(std::move(controller));
    }

    for (const pugi::xml_node node : root.children("Device")) {
        auto device = parseDevice(node);
        if (!device) {
            return std::unexpected(std::move(device.error()));
        }
        config.devices.push_back(std::move(*device));
    }

    for (const pugi::xml_node node : root.children("Activity")) {
        auto activity = parseActivity(node);
        if (!activity) {
            return std::unexpected(std::move(activity.error()));
        }
        config.activities.push_back(std::move(*activity));
    }

    return config;
}

Result<model::RemoteConfig> readUserConfiguration(const std::filesystem::path& path) {
    // Разрешаем указывать как сам файл, так и папку резервной копии.
    std::error_code fsError;
    std::filesystem::path file = path;
    if (std::filesystem::is_directory(path, fsError)) {
        file = path / kUserConfigurationFileName;
    }

    if (!std::filesystem::exists(file, fsError)) {
        return makeError(ErrorCode::NotFound, "file not found: %1", {pathToUtf8(file)});
    }

    std::ifstream stream(file, std::ios::binary);
    if (!stream) {
        return makeError(ErrorCode::Io, "could not open the file: %1", {pathToUtf8(file)});
    }
    const std::string content{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    if (stream.bad()) {
        return makeError(ErrorCode::Io, "error reading the file: %1", {pathToUtf8(file)});
    }

    auto config = parseUserConfiguration(content);
    if (!config) {
        // Добавляем имя файла, чтобы было понятно, какой именно файл испорчен.
        return wrapError(config.error(), "%1", {pathToUtf8(file)});
    }
    return config;
}

std::string_view firmwareDeviceType(std::string_view type) {
    // Имена из таблицы типов app-main.swf Harmony 900.
    if (type == "MediaCenter") return "MediaCenterPC";
    if (type == "Lighting") return "Light";
    return type;
}

Result<void> normalizeFirmwareDeviceTypes(std::string& xml) {
    pugi::xml_document document;
    if (auto loaded = detail::loadDom(document, xml); !loaded) {
        return loaded;
    }
    for (const auto& device : document.child("Root").children("Device")) {
        auto type = device.child("Type").text();
        const std::string_view old = type.get();
        const auto canonical = firmwareDeviceType(old);
        if (canonical != old) {
            type.set(canonical.data());
        }
    }
    xml = detail::saveDom(document);
    return {};
}

} // namespace harmony::formats
