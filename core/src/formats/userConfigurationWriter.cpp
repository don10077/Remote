/**
 * @file userConfigurationWriter.cpp
 * @brief P1: модель конфигурации → UserConfiguration.xml.
 *
 * Решения писателя (их утверждают тесты `tests/formats/userConfigurationWriterTest.cpp`):
 *
 * 1. Пишет только то, что хранит модель (правило 9): не придумывает свойства, числа и пустые
 *    блоки. Значение `Transport::Ir` — отсутствие текста в файле, поэтому `<Transport>` не
 *    пишется; `<Delay>` — только когда задержка есть; значок — только когда он есть.
 * 2. Форма кнопки — измеренная по настоящим файлам: физическая клавиша — имя без позиции,
 *    экранная кнопка — без атрибута `name`. Позиция пишется для экранной кнопки всегда; для
 *    именованной клавиши — только когда она не ноль (в файлах клавиш с позицией нет).
 * 3. Порядок элементов держится один для всех семейств (решение шага X4): разборщику порядок
 *    дочерних элементов не важен. Device — Id, Type, Manufacturer, Model, [ControllerId],
 *    Properties, Presentation, States, Numeric, Commands; Activity — Id, Type, Properties,
 *    Presentation, EnterActions, Role, Power.
 * 4. Состояния и входы: `<State>` пишутся из `Device::states`; если состояний нет, но входы есть
 *    (модель, собранная программой), пишется состояние `Input` из поля `inputs` — прежний путь.
 *    Шаги активности пишутся из `Activity::steps`; если шагов нет, а входы есть, пишется
 *    `SetValue` по каждому входу.
 *
 * Модель хранит и блоки документа: пользователя, контроллеры, хеш протоколов и факты пустых
 * `<ChannelList>`/`<Presentation>` роли. Писатель пишет их из полей; чего в модели нет, того
 * в файле не появляется. Пометка «не отправлять на пульт» (`Device::notSent`,
 * `Activity::notSent`) пишется комментарием `harmony:not-sent` первым в элементе — это тоже
 * данные модели, и без них документ, собранный из модели, терял бы пометку.
 */

#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/model/remoteConfig.h"
#include "harmony/core/remoteFamily.h"
#include "../xmlDom.h"

#include <pugixml.hpp>
#include <string>
#include <string_view>

namespace harmony::formats {
namespace {

using detail::appendProperty;
using detail::appendText;

/// Текстовый элемент пишется, только когда данные есть: писатель не создаёт пустые элементы.
void appendData(pugi::xml_node parent, const char* name, std::string_view value) {
    if (!value.empty()) {
        appendText(parent, name, value);
    }
}

/// Один шаг действия: Target, Operation и параметры в порядке файла.
void appendStep(pugi::xml_node parent, const model::ActionStep& step) {
    pugi::xml_node action = parent.append_child("Action");
    appendData(action, "Target", step.target);
    if (step.operation.empty() && step.parameters.empty()) {
        return;
    }
    pugi::xml_node operation = action.append_child("Operation");
    appendData(operation, "Name", step.operation);
    for (const auto& [name, value] : step.parameters) {
        appendText(operation, "Parameter", value).append_attribute("name") = name.c_str();
    }
}

void appendButton(pugi::xml_node group, const model::Button& button) {
    pugi::xml_node node = group.append_child("Button");
    const bool physical = !button.name.empty();
    if (physical) {
        node.append_attribute("name") = button.name.c_str();
    }
    // В настоящих файлах <Label> есть у каждой кнопки, даже пустой (492 из 793 у 900).
    appendText(node, "Label", button.label);
    appendData(node, "Icon", button.icon);
    if (!physical || button.position != 0) {
        appendText(node, "Position", std::to_string(button.position));
    }
    appendData(node, "ActionId", button.actionId);
}

void appendGroup(pugi::xml_node presentation, const model::ControlGroup& group) {
    pugi::xml_node node = presentation.append_child("ControlGroup");
    node.append_attribute("name") = group.name.c_str();
    for (const auto& button : group.buttons) {
        appendButton(node, button);
    }
}

/// Группа действий состояния: имя группы — имя элемента файла; внутри — элементы в порядке файла.
void appendStateGroup(pugi::xml_node state, const model::StateActionGroup& group) {
    pugi::xml_node node = state.append_child(group.name.c_str());
    for (const auto& action : group.actions) {
        if (action.kind.empty()) {
            // StartAction: <Action> лежит прямо в группе, без элемента-обёртки.
            for (const auto& step : action.steps) {
                appendStep(node, step);
            }
            continue;
        }
        pugi::xml_node item = node.append_child(action.kind.c_str());
        for (const auto& step : action.steps) {
            appendStep(item, step);
        }
        appendData(item, "Name", action.value);
    }
}

void appendState(pugi::xml_node states, const model::DeviceState& state) {
    pugi::xml_node node = states.append_child("State");
    appendData(node, "Id", state.id);
    for (const auto& value : state.values) {
        appendText(node, "Value", value);
    }
    if (state.delayMs) {
        appendText(node, "Delay", std::to_string(*state.delayMs));
    }
    for (const auto& group : state.groups) {
        appendStateGroup(node, group);
    }
}

void appendNumeric(pugi::xml_node device, const model::NumericKeyboard& numeric) {
    pugi::xml_node node = device.append_child("Numeric");
    appendText(node, "FixedDigits", std::to_string(numeric.fixedDigits));
    for (const auto& section : numeric.sections) {
        pugi::xml_node block = node.append_child(section.c_str());
        for (const auto& [name, key] : numeric.keys) {
            if (name != section) {
                continue;
            }
            pugi::xml_node digit = block.append_child("Digit");
            digit.append_attribute("value") = std::to_string(key.value).c_str();
            appendStep(digit, key.step);
        }
    }
}

void appendUser(pugi::xml_node root, const model::DocumentUser& user) {
    if (user.id.empty() && user.properties.empty() && !user.presentation &&
        user.firstName.empty() && user.lastName.empty()) {
        return;
    }
    pugi::xml_node node = root.append_child("User");
    appendData(node, "Id", user.id);
    if (!user.properties.empty()) {
        pugi::xml_node properties = node.append_child("Properties");
        for (const auto& [name, value] : user.properties) {
            appendProperty(properties, name.c_str(), value);
        }
    }
    if (user.presentation || !user.firstName.empty() || !user.lastName.empty()) {
        pugi::xml_node presentation = node.append_child("Presentation");
        // Текстовые поля пульт пишет парой тегов даже пустыми: <FirstName></FirstName>.
        appendText(presentation, "FirstName", user.firstName);
        appendText(presentation, "LastName", user.lastName);
    }
}

void appendController(pugi::xml_node root, const model::DocumentController& controller) {
    pugi::xml_node node = root.append_child("Controller");
    appendData(node, "Id", controller.id);
    appendData(node, "Type", controller.type);
    appendData(node, "Manufacturer", controller.manufacturer);
    appendData(node, "Model", controller.model);
    // У контроллера <Properties> есть всегда, даже пустой: так в измеренном файле 900.
    pugi::xml_node properties = node.append_child("Properties");
    for (const auto& [name, value] : controller.properties) {
        appendProperty(properties, name.c_str(), value);
    }
    if (!controller.label.empty()) {
        appendText(node.append_child("Presentation"), "Label", controller.label);
    }
}

void appendDevice(pugi::xml_node root, const model::Device& device) {
    pugi::xml_node node = root.append_child("Device");
    // Пометка «не отправлять на пульт» — первый дочерний узел, как её ставит редактор.
    if (device.notSent) node.append_child(pugi::node_comment).set_value(model::kNotSentMarker);
    appendData(node, "Id", device.id);
    appendData(node, "Type", device.type);
    appendData(node, "Manufacturer", device.manufacturer);
    appendData(node, "Model", device.model);
    if (device.controllerId) {
        appendText(node, "ControllerId", std::to_string(*device.controllerId));
    }
    if (!device.properties.empty()) {
        pugi::xml_node properties = node.append_child("Properties");
        for (const auto& [name, value] : device.properties) {
            appendProperty(properties, name.c_str(), value);
        }
    }
    if (!device.label.empty() || !device.controlGroups.empty() || device.hasChannelList) {
        pugi::xml_node presentation = node.append_child("Presentation");
        appendData(presentation, "Label", device.label);
        if (device.hasChannelList) {
            presentation.append_child("ChannelList");
        }
        for (const auto& group : device.controlGroups) {
            appendGroup(presentation, group);
        }
    }

    const bool hasInputState = device.states.empty() && !device.inputs.empty();
    if (!device.states.empty() || hasInputState) {
        pugi::xml_node states = node.append_child("States");
        for (const auto& state : device.states) {
            appendState(states, state);
        }
        if (hasInputState) {
            pugi::xml_node state = states.append_child("State");
            appendText(state, "Id", "Input");
            for (const auto& input : device.inputs) {
                appendText(state, "Value", input);
            }
        }
    }

    if (device.numeric) {
        appendNumeric(node, *device.numeric);
    }

    if (!device.commands.empty() || !device.timing.empty()) {
        pugi::xml_node commands = node.append_child("Commands");
        // Паузы команд — свойства блока <Commands>, а не устройства.
        if (!device.timing.empty()) {
            pugi::xml_node properties = commands.append_child("Properties");
            for (const auto& [name, value] : device.timing) {
                appendProperty(properties, name.c_str(), value);
            }
        }
        for (const auto& command : device.commands) {
            pugi::xml_node item = commands.append_child("Command");
            appendData(item, "Name", command.name);
            // Device Sequence — когда модель хранит ссылки; иначе числа протокола и кода.
            const auto storage = (command.press || command.hold) ? IrStorage::DeviceSequence
                                                                 : IrStorage::ProtocolCode;
            detail::appendCommandData(item, command, storage);
            if (command.transport != model::Transport::Ir) {
                appendText(item, "Transport", detail::transportName(command.transport));
            }
            appendData(item, "ProtocolName", command.protocolName);
            appendData(item, "Native", command.native);
            if (command.fromDatabase) {
                appendText(item, "CodeSource", "Database");
            }
            if (!command.disabledFor.empty()) {
                // Модели, для которых команда выключена: через запятую.
                std::string models;
                for (const auto& remoteId : command.disabledFor) {
                    if (!models.empty()) {
                        models += ',';
                    }
                    models += remoteId;
                }
                appendText(item, "DisabledFor", models);
            }
        }
    }
}

void appendActivity(pugi::xml_node root, const model::Activity& activity) {
    pugi::xml_node node = root.append_child("Activity");
    if (activity.notSent) node.append_child(pugi::node_comment).set_value(model::kNotSentMarker);
    appendData(node, "Id", activity.id);
    appendData(node, "Type", activity.type);
    if (!activity.properties.empty()) {
        pugi::xml_node properties = node.append_child("Properties");
        for (const auto& [name, value] : activity.properties) {
            appendProperty(properties, name.c_str(), value);
        }
    }
    if (!activity.label.empty() || !activity.controlGroups.empty() || activity.hasChannelList) {
        pugi::xml_node presentation = node.append_child("Presentation");
        appendData(presentation, "Label", activity.label);
        if (activity.hasChannelList) {
            presentation.append_child("ChannelList");
        }
        for (const auto& group : activity.controlGroups) {
            appendGroup(presentation, group);
        }
    }

    if (!activity.steps.empty() || !activity.inputs.empty()) {
        pugi::xml_node enter = node.append_child("EnterActions");
        for (const auto& step : activity.steps) {
            appendStep(enter, step);
        }
        if (activity.steps.empty()) {
            for (const auto& [deviceId, input] : activity.inputs) {
                detail::appendSetValue(enter, deviceId, "Input", input);
            }
        }
    }

    for (const auto& role : activity.roles) {
        pugi::xml_node item = node.append_child("Role");
        appendData(item, "Name", role.name);
        appendData(item, "DeviceId", role.deviceId);
        if (role.presentation) {
            item.append_child("Presentation");
        }
    }

    if (!activity.powerOn.empty() || !activity.powerOff.empty()) {
        pugi::xml_node power = node.append_child("Power");
        for (const auto& id : activity.powerOn) appendText(power, "On", id);
        for (const auto& id : activity.powerOff) appendText(power, "Off", id);
    }
}

} // namespace

std::string writeUserConfiguration(const model::RemoteConfig& config) {
    pugi::xml_document document;
    pugi::xml_node root = document.append_child("Root");

    // Хеш в файле живёт дважды: свойством ProtocolCacheHash и <Protocols><Hash>. Модель
    // хранит его один раз; писатель восстанавливает оба места из одного значения.
    const std::string protocolsHash = config.protocolsHash.value_or(config.property("ProtocolCacheHash"));

    if (!config.properties.empty() || !protocolsHash.empty() || !config.sourceFormat.empty()) {
        pugi::xml_node properties = root.append_child("Properties");
        if (!protocolsHash.empty()) {
            appendProperty(properties, "ProtocolCacheHash", protocolsHash);
        }
        // Формат источника — поле модели; писатель восстанавливает из него строку файла.
        if (!config.sourceFormat.empty()) {
            appendProperty(properties, kSourceFormatProperty, config.sourceFormat);
        }
        for (const auto& [name, value] : config.properties) {
            if ((name == "ProtocolCacheHash" && !protocolsHash.empty()) ||
                (name == kSourceFormatProperty && !config.sourceFormat.empty())) {
                continue;
            }
            appendProperty(properties, name.c_str(), value);
        }
    }

    appendUser(root, config.user);
    for (const auto& controller : config.controllers) {
        appendController(root, controller);
    }
    for (const auto& device : config.devices) {
        appendDevice(root, device);
    }
    for (const auto& activity : config.activities) {
        appendActivity(root, activity);
    }
    if (!protocolsHash.empty()) {
        appendText(root.append_child("Protocols"), "Hash", protocolsHash);
    }

    return detail::saveDom(document);
}

} // namespace harmony::formats
