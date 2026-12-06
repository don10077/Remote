/**
 * @file formats/actionLists.cpp
 * @brief ActionLists.xml: синхронизация действий, шаги макросов и перенос на новое устройство.
 *
 * Здесь живёт весь разбор XML-файла действий. Документ конфигурации держит только текст
 * (отдельного файла или встроенного в UserConfiguration.xml) и не работает с pugixml сам.
 */

#include "../actionLists.h"
#include "../xmlDom.h"
#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/macro.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

namespace harmony::detail {

namespace {

/// Действия всех кнопок в порядке появления в файле: сначала устройства, затем активности.
std::vector<std::string> usedActions(const model::RemoteConfig& config) {
    std::vector<std::string> ordered;
    std::set<std::string> seen;
    auto collect = [&](const std::vector<model::ControlGroup>& groups) {
        for (const auto& group : groups) {
            for (const auto& button : group.buttons) {
                if (!button.actionId.empty() && seen.insert(button.actionId).second) {
                    ordered.push_back(button.actionId);
                }
            }
        }
    };
    for (const auto& device : config.devices) {
        collect(device.controlGroups);
    }
    for (const auto& activity : config.activities) {
        collect(activity.controlGroups);
    }
    return ordered;
}

/// Части имени действия «<устройство>_<команда>_<модификатор>»; в команде бывают «_».
struct ActionName {
    std::string device;
    std::string command;
    std::string modifier;
};

std::optional<ActionName> splitAction(const std::string& name) {
    const auto first = name.find('_');
    const auto last = name.rfind('_');
    if (first == std::string::npos || last <= first + 1 || last + 1 >= name.size()) {
        return std::nullopt;
    }
    ActionName parts{name.substr(0, first), name.substr(first + 1, last - first - 1),
                     name.substr(last + 1)};
    if (parts.modifier != "Hold" && parts.modifier != "Press") {
        return std::nullopt;
    }
    return parts;
}

/// Добавляет <ActionList> перед узлом @p before (или в конец корня, если его нет).
void insertActionList(pugi::xml_node root, pugi::xml_node before, const std::string& name,
                      const ActionName& parts) {
    pugi::xml_node list = before ? root.insert_child_before("ActionList", before)
                                 : root.append_child("ActionList");
    list.append_attribute("name") = name.c_str();
    pugi::xml_node action = list.append_child("Action");
    appendText(action, "Target", "Device");
    pugi::xml_node operation = action.append_child("Operation");
    appendText(operation, "Name", "SendCommand");
    appendText(operation, "Parameter", parts.device).append_attribute("name") = "DeviceId";
    appendText(operation, "Parameter", parts.command).append_attribute("name") = "Command";
    appendText(operation, "Parameter", parts.modifier).append_attribute("name") = "Modifier";
}

/**
 * @brief Приводит определения действий в корне к набору имён, на которые ссылаются кнопки.
 *
 * Свои определения без кнопок убираются, недостающие добавляются перед @p before
 * (пусто — в конец корня). Записи с именами другого вида не трогаются: их назначение
 * нам неизвестно.
 * @return true, если дерево изменилось.
 */
bool syncDefinitions(pugi::xml_node root, const std::vector<std::string>& used,
                     pugi::xml_node before) {
    const std::set<std::string> usedSet(used.begin(), used.end());
    bool changed = false;

    // Убираем действия, на которые больше не ссылается ни одна кнопка.
    std::set<std::string> present;
    for (pugi::xml_node list = root.child("ActionList"); list;) {
        pugi::xml_node next = list.next_sibling("ActionList");
        const std::string name = list.attribute("name").value();
        // Свои макросы («<id>_macro_<N>») без кнопок тоже убираются.
        if (!usedSet.contains(name) && (splitAction(name) || isMacroAction(name))) {
            root.remove_child(list);
            changed = true;
        } else {
            present.insert(name);
        }
        list = next;
    }

    // Недостающие — перед @p before (или в конце корня).
    for (const std::string& name : used) {
        if (present.contains(name)) {
            continue;
        }
        if (const auto parts = splitAction(name)) {
            insertActionList(root, before, name, *parts);
            changed = true;
        }
    }
    return changed;
}

/// Записывает хеш протоколов в свойство и в <Protocols><Hash>, если он отличается.
void setHash(pugi::xml_node root, const std::string& hash) {
    pugi::xml_node properties = root.child("Properties");
    if (!properties) {
        properties = root.append_child("Properties");
    }
    pugi::xml_node property = properties.find_child_by_attribute("Property", "name", "ProtocolCacheHash");
    if (!property) {
        property = properties.prepend_child("Property");
        property.append_attribute("name") = "ProtocolCacheHash";
    }
    if (hash != property.text().get()) {
        property.text() = hash.c_str();
    }
    pugi::xml_node protocols = root.child("Protocols");
    if (!protocols) {
        protocols = root.append_child("Protocols");
    }
    pugi::xml_node node = protocols.child("Hash");
    if (!node) {
        node = protocols.append_child("Hash");
    }
    if (hash != node.text().get()) {
        node.text() = hash.c_str();
    }
}

/// Параметр операции по имени.
std::string parameter(pugi::xml_node operation, const char* name) {
    return std::string(textOf(operation.find_child_by_attribute("Parameter", "name", name)));
}

/// Текст длительности паузы SendDelay (параметр «Delay»).
std::string delayText(pugi::xml_node operation) {
    // Пульт читает «Delay» (так пишут конфигурации Logitech, по данным afterglow).
    return std::string(textOf(operation.find_child_by_attribute("Parameter", "name", "Delay")));
}

int number(const std::string& text) {
    int value = 0;
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    return ec == std::errc{} && end == text.data() + text.size() ? std::max(0, value) : 0;
}

/// <Action> → шаг макроса.
MacroStep readStep(pugi::xml_node action) {
    const pugi::xml_node operation = action.child("Operation");
    const std::string_view name = textOf(operation.child("Name"));
    MacroStep out;
    out.deviceId = parameter(operation, "DeviceId");
    StateStep& step = out.step;
    if (name == "SendCommand") {
        step.kind = StateStep::Kind::Command;
        step.command = parameter(operation, "Command");
        step.hold = parameter(operation, "Modifier") == "Hold";
        step.durationMs = number(parameter(operation, "Duration"));
    } else if (name == "SendDelay") {
        step.kind = StateStep::Kind::Delay;
        step.delayMs = number(delayText(operation));
    } else if (name == "SetValue") {
        step.kind = StateStep::Kind::SetValue;
        step.state = parameter(operation, "State");
        step.value = parameter(operation, "Value");
    } else {
        step.kind = StateStep::Kind::Other;
        step.modelStep.target = std::string(textOf(action.child("Target")));
        step.modelStep.operation = std::string(name);
        for (const pugi::xml_node item : operation.children("Parameter")) {
            step.modelStep.parameters.emplace_back(item.attribute("name").value(),
                                                   std::string(textOf(item)));
        }
    }
    return out;
}

/// Шаг → <Action> в списке.
void writeStep(pugi::xml_node list, const MacroStep& item) {
    const StateStep& step = item.step;
    if (step.kind == StateStep::Kind::Other) {
        pugi::xml_node action = list.append_child("Action");
        appendText(action, "Target", step.modelStep.target);
        pugi::xml_node operation = action.append_child("Operation");
        appendText(operation, "Name", step.modelStep.operation);
        for (const auto& [key, value] : step.modelStep.parameters) {
            appendText(operation, "Parameter", value).append_attribute("name") = key.c_str();
        }
        return;
    }
    pugi::xml_node action = list.append_child("Action");
    appendText(action, "Target", "Device");
    pugi::xml_node operation = action.append_child("Operation");
    auto param = [&operation](const char* name, const std::string& value) {
        appendText(operation, "Parameter", value).append_attribute("name") = name;
    };
    switch (step.kind) {
    case StateStep::Kind::Command:
        appendText(operation, "Name", "SendCommand");
        param("DeviceId", item.deviceId);
        param("Command", step.command);
        param("Modifier", step.hold ? "Hold" : "Press");
        if (step.durationMs > 0) {
            param("Duration", std::to_string(step.durationMs));
        }
        break;
    case StateStep::Kind::Delay:
        appendText(operation, "Name", "SendDelay");
        param("DeviceId", item.deviceId);
        param("Delay", std::to_string(std::max(0, step.delayMs)));
        break;
    case StateStep::Kind::SetValue:
        appendText(operation, "Name", "SetValue");
        param("DeviceId", item.deviceId);
        param("State", step.state);
        param("Value", step.value);
        break;
    case StateStep::Kind::Other:
        break;
    }
}

/// Меняет параметр операции; параметра нет — ничего не делает.
void setParameter(pugi::xml_node operation, const char* name, const std::string& value) {
    operation.find_child_by_attribute("Parameter", "name", name).text() = value.c_str();
}

/**
 * @brief Переводит шаг макроса прежнего устройства на новое.
 * @return false — шаг надо убрать (DeviceId не меняется).
 */
bool retargetOperation(pugi::xml_node operation, const MacroRetarget& context,
                       MacroRetargetCounts& counts) {
    const std::string_view kind = textOf(operation.child("Name"));
    bool keep = true;
    if (kind == "SendCommand") {
        const std::string command = context.mapped(parameter(operation, "Command"));
        keep = !command.empty();
        if (keep) {
            setParameter(operation, "Command", command);
            ++counts.steps;
        } else {
            ++counts.removed;
        }
    } else if (kind == "SetValue" && parameter(operation, "State") == "Input") {
        keep = std::ranges::find(context.newInputs, parameter(operation, "Value")) != context.newInputs.end();
        if (!keep) {
            ++counts.inputsLost;
        }
    } else if (kind == "SetValue" && parameter(operation, "State") == "Power") {
        keep = context.newPowerControlled; // вручную — пульт его не включает
    }
    if (keep) {
        setParameter(operation, "DeviceId", context.newId);
    }
    return keep;
}

} // namespace

Result<std::string> syncActionLists(const std::string& existing, const model::RemoteConfig& config,
                                    const std::string& protocolHash, const std::string& lastUpdated) {
    pugi::xml_document document;
    pugi::xml_node root;
    if (existing.empty()) {
        root = document.append_child("Root");
        pugi::xml_node properties = root.append_child("Properties");
        appendProperty(properties, "ProtocolCacheHash", protocolHash);
        appendProperty(properties, "LastUpdated", lastUpdated);
        appendText(root.append_child("Protocols"), "Hash", protocolHash);
    } else {
        if (auto loaded = loadDom(document, existing); !loaded) {
            return wrapError(ErrorCode::Format, loaded.error(), "%1", {std::string(kActionListsFileName)});
        }
        root = document.child("Root");
        if (!root) {
            return makeError(ErrorCode::Format, "%1: no root element <Root>", {std::string(kActionListsFileName)});
        }
    }

    // Недостающие — после последнего действия (перед свойствами файла).
    syncDefinitions(root, usedActions(config), root.child("Properties"));

    if (!protocolHash.empty()) {
        setHash(root, protocolHash);
    }
    return saveDom(document);
}

Result<std::string> syncEmbeddedActionLists(const std::string& xml,
                                            const model::RemoteConfig& config) {
    pugi::xml_document document;
    if (auto loaded = loadDom(document, xml); !loaded) {
        return wrapError(ErrorCode::Format, loaded.error(), "%1",
                         {std::string(formats::kUserConfigurationFileName)});
    }
    pugi::xml_node root = document.child("Root");
    if (!root) {
        return makeError(ErrorCode::Format, "%1: no root element <Root>",
                         {std::string(formats::kUserConfigurationFileName)});
    }

    // Ничего не изменилось — отдаём исходный текст байт в байт: сохранение без правок
    // не должно переписывать файл.
    if (!syncDefinitions(root, usedActions(config), {})) {
        return xml;
    }
    return saveDom(document);
}

Result<std::string> extractEmbeddedActionLists(std::string_view userConfigurationXml) {
    pugi::xml_document document;
    if (auto loaded = loadDom(document, std::string(userConfigurationXml)); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    const pugi::xml_node root = document.child("Root");
    if (!root) {
        return makeError(ErrorCode::Format, "%1: no root element <Root>",
                         {std::string(formats::kUserConfigurationFileName)});
    }
    pugi::xml_document lists;
    pugi::xml_node listsRoot = lists.append_child("Root");
    bool any = false;
    for (const pugi::xml_node list : root.children("ActionList")) {
        listsRoot.append_copy(list);
        any = true;
    }
    return any ? saveDom(lists) : std::string();
}

Result<std::string> embedActionLists(std::string_view userConfigurationXml,
                                     std::string_view actionListsXml) {
    if (actionListsXml.empty()) {
        return std::string(userConfigurationXml);
    }
    pugi::xml_document document;
    if (auto loaded = loadDom(document, std::string(userConfigurationXml)); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    pugi::xml_node root = document.child("Root");
    if (!root) {
        return makeError(ErrorCode::Format, "%1: no root element <Root>",
                         {std::string(formats::kUserConfigurationFileName)});
    }
    pugi::xml_document lists;
    if (auto loaded = loadDom(lists, std::string(actionListsXml)); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    for (const pugi::xml_node list : lists.child("Root").children("ActionList")) {
        root.append_copy(list);
    }
    return saveDom(document);
}

Result<std::set<std::string>> actionListNames(std::string_view actionListsXml) {
    std::set<std::string> names;
    if (actionListsXml.empty()) {
        return names;
    }
    pugi::xml_document document;
    if (auto loaded = loadDom(document, std::string(actionListsXml)); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    const pugi::xml_node root = document.child("Root");
    if (!root) {
        return makeError(ErrorCode::Format, "%1: no root element <Root>",
                         {std::string(kActionListsFileName)});
    }
    for (const pugi::xml_node list : root.children("ActionList")) {
        names.emplace(list.attribute("name").value());
    }
    return names;
}

Result<Macro> readMacro(std::string_view actionListsXml, const std::string& actionId) {
    if (actionListsXml.empty()) {
        return makeError(ErrorCode::NotFound, "no macro %1", {actionId});
    }
    pugi::xml_document document;
    if (auto loaded = loadDom(document, std::string(actionListsXml)); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    const pugi::xml_node list =
        document.child("Root").find_child_by_attribute("ActionList", "name", actionId.c_str());
    if (!list) {
        return makeError(ErrorCode::NotFound, "no macro %1", {actionId});
    }
    Macro steps;
    for (const pugi::xml_node action : list.children("Action")) {
        steps.push_back(readStep(action));
    }
    return steps;
}

Result<std::string> writeMacro(std::string_view actionListsXml, const std::string& name,
                               const Macro& steps) {
    pugi::xml_document document;
    pugi::xml_node root;
    if (actionListsXml.empty()) {
        root = document.append_child("Root");
    } else {
        if (auto loaded = loadDom(document, std::string(actionListsXml)); !loaded) {
            return std::unexpected(std::move(loaded.error()));
        }
        root = document.child("Root");
        if (!root) {
            return makeError(ErrorCode::Format, "%1: no root element <Root>",
                             {std::string(kActionListsFileName)});
        }
    }

    pugi::xml_node list = root.find_child_by_attribute("ActionList", "name", name.c_str());
    if (list) {
        while (list.first_child()) {
            list.remove_child(list.first_child());
        }
    } else {
        pugi::xml_node before = root.child("Properties");
        list = before ? root.insert_child_before("ActionList", before) : root.append_child("ActionList");
        list.append_attribute("name") = name.c_str();
    }
    for (const MacroStep& step : steps) {
        writeStep(list, step);
    }
    return saveDom(document);
}

std::vector<std::string> macroNamesUsingCommand(std::string_view actionListsXml,
                                                const std::string& deviceId,
                                                const std::string& command) {
    std::vector<std::string> names;
    if (actionListsXml.empty()) {
        return names;
    }
    pugi::xml_document document;
    if (!loadDom(document, std::string(actionListsXml))) {
        return names;
    }
    auto sends = [&](pugi::xml_node scope) {
        bool found = false;
        struct Walker final : pugi::xml_tree_walker {
            const std::string* deviceId = nullptr;
            const std::string* name = nullptr;
            bool* found = nullptr;
            bool for_each(pugi::xml_node& node) override {
                if (std::string_view(node.name()) == "Operation") {
                    const auto device = textOf(node.find_child_by_attribute("Parameter", "name", "DeviceId"));
                    const auto sent = textOf(node.find_child_by_attribute("Parameter", "name", "Command"));
                    if (device == *deviceId && sent == *name) {
                        *found = true;
                    }
                }
                return !*found;
            }
        } walker;
        walker.deviceId = &deviceId;
        walker.name = &command;
        walker.found = &found;
        scope.traverse(walker);
        return found;
    };
    for (const pugi::xml_node list : document.child("Root").children("ActionList")) {
        const std::string listName = list.attribute("name").value();
        if (isMacroAction(listName) && sends(list)) {
            names.push_back(listName);
        }
    }
    return names;
}

Result<MacroChanges> retargetMacros(std::string_view actionListsXml,
                                    const std::set<std::string>& names,
                                    const MacroRetarget& context) {
    MacroChanges result;
    if (names.empty()) {
        return result;
    }
    pugi::xml_document document;
    if (auto loaded = loadDom(document, std::string(actionListsXml)); !loaded) {
        return std::unexpected(std::move(loaded.error()));
    }
    pugi::xml_node root = document.child("Root");
    if (!root) {
        return makeError(ErrorCode::Format, "%1: no root element <Root>",
                         {std::string(kActionListsFileName)});
    }
    for (const std::string& name : names) {
        pugi::xml_node list = root.find_child_by_attribute("ActionList", "name", name.c_str());
        if (!list) {
            continue;
        }
        for (pugi::xml_node action = list.child("Action"); action;) {
            const pugi::xml_node next = action.next_sibling("Action");
            if (parameter(action.child("Operation"), "DeviceId") == context.oldId) {
                result.changed.insert(name);
                if (!retargetOperation(action.child("Operation"), context, result.counts)) {
                    list.remove_child(action);
                }
            }
            action = next;
        }
        if (!list.child("Action")) {
            result.emptied.insert(name);
        }
    }
    if (!result.changed.empty()) {
        result.actionLists = saveDom(document);
    }
    return result;
}

} // namespace harmony::detail
