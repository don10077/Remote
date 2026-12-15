/**
 * @file modelMigration.cpp
 * @brief X4: перенос устройств, активностей и назначений на целевую модель.
 *
 * Тесты — `tests/modelMigrationTest.cpp`.
 */

#include "harmony/core/modelMigration.h"

#include "harmony/core/buttonIcons.h"
#include "harmony/core/keyVocabulary.h"
#include "harmony/core/remoteFamily.h"
#include "xmlDom.h"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>

namespace harmony {

const MigrationItem* MigrationReport::find(std::string_view name, MigrationKind kind) const {
    for (const auto& item : items) {
        if (item.kind == kind && item.name == name) {
            return &item;
        }
    }
    return nullptr;
}

std::vector<MigrationItem> MigrationReport::reported() const {
    std::vector<MigrationItem> found;
    for (const auto& item : items) {
        if (item.outcome == MigrationOutcome::Reported) {
            found.push_back(item);
        }
    }
    return found;
}

std::vector<MigrationItem> MigrationReport::converted() const {
    std::vector<MigrationItem> found;
    for (const auto& item : items) {
        if (item.outcome == MigrationOutcome::Converted) {
            found.push_back(item);
        }
    }
    return found;
}

bool MigrationReport::blocksExport() const {
    return !reported().empty();
}

void MigrationReport::add(MigrationKind kind, const std::string& name, MigrationOutcome outcome,
                          std::string reason, bool blocks) {
    items.push_back(MigrationItem{kind, name, outcome, std::move(reason), blocks});
}

namespace {

void add(MigrationReport& report, MigrationKind kind, const std::string& name,
         MigrationOutcome outcome, std::string reason, bool blocks = false) {
    report.add(kind, name, outcome, std::move(reason), blocks);
}

bool iconIsKnown(const ModelInfo& model, std::string_view icon) {
    const auto names = buttonIcons(model);
    return std::find(names.begin(), names.end(), icon) != names.end();
}

/// Добавляет назначение в группу целевого формата, создавая её при первом использовании.
void appendButton(std::vector<model::ControlGroup>& groups, const std::string& name,
                  model::Button button) {
    auto found = std::ranges::find(groups, name, &model::ControlGroup::name);
    if (found == groups.end()) {
        groups.push_back({name, {std::move(button)}});
    } else {
        found->buttons.push_back(std::move(button));
    }
}

/**
 * @brief Свойства страниц активности целевого семейства.
 *
 * 1100 включает каждую страницу своим свойством: по одному `ControlGroup_<страница>` на
 * каждую страницу с кнопками (замер 30.11 по настоящему config 1100). Два общих флага 900
 * это семейство не читает, поэтому они заменяются постраничными, а не теряются молча.
 *
 * @return пустая строка — свойства не изменились: семейство читает общие флаги или о
 * страницах ничего не известно.
 */
std::string pagePropertyReason(const ModelInfo& model,
                               const std::vector<model::ControlGroup>& groups,
                               std::vector<model::Property>& properties) {
    if (pagePropertyStyleOf(model.architecture) != PagePropertyStyle::PerGroupFlags) {
        return {};
    }

    std::vector<std::string> pages;
    for (const auto& group : groups) {
        if (!group.buttons.empty()) pages.push_back(group.name);
    }
    if (pages.empty()) return {};

    std::erase_if(properties, [](const model::Property& property) {
        return property.first == "ControlGroup_Soft Buttons" ||
               property.first == "ControlGroup_Hard Buttons";
    });
    for (const auto& page : pages) {
        const std::string key = "ControlGroup_" + page;
        if (std::ranges::find(properties, key, &model::Property::first) == properties.end()) {
            properties.emplace_back(key, "True");
        }
    }

    std::string reason = "page properties of the target model: ";
    for (std::size_t i = 0; i < pages.size(); ++i) {
        if (i != 0) reason += ", ";
        reason += pages[i];
    }
    return reason;
}

/// Именованные ячейки активностей Device Sequence записываются без Position.
const char* namedActivityGroup(const KeyPlacement& placement) {
    if (!placement.fixed) return nullptr;
    if (placement.screen == "keypad") return "Numbers";
    if (placement.screen == "transport") return "Transport";
    return nullptr;
}

/// Переносит назначения одного устройства или активности в группы целевого формата.
void migrateButtons(MigrationReport& report, const ModelInfo& model, const ModelKeys& keys,
                    const std::string& targetRole, std::span<const ScreenCell> cells,
                    const std::vector<model::ControlGroup>& source,
                    std::vector<model::ControlGroup>& target) {
    std::vector<std::string> names;
    for (const auto& group : source) {
        for (const auto& button : group.buttons) {
            if (!button.name.empty()) names.push_back(button.name);
        }
    }
    std::vector<model::Button> sideKeys;
    const auto plan = planKeyMapping(keys, names, cells, targetRole);
    const bool namedActivityScreens =
        targetRole == "activity" && irStorageOf(model.architecture) == IrStorage::DeviceSequence;
    const auto usesMiscPosition = [&targetRole](const KeyPlacement& place) {
        return place.screen == targetRole || place.screen == "command";
    };

    // Имя страницы берётся из источника: config 1100 (skin 63) хранит страницы именами групп
    // (`Misc`, `Transport`, `Numbers`, `Discs`, `GameController`), и писатель не должен
    // переименовывать страницу, где у источника были кнопки.
    if (namedActivityScreens) {
        for (const auto& group : source) {
            if (group.buttons.empty() || group.name == "HardButtons") continue;
            if (std::ranges::find(target, group.name, &model::ControlGroup::name) == target.end())
                target.push_back({group.name, {}});
        }
    }

    // У владельца один список позиций Misc. Места других экранов имеют своё значение
    // только в именованных группах, в общем списке такие кнопки получают свободные места.
    std::set<int> used;
    std::vector<std::vector<int>> miscPositions(plan.size());
    for (std::size_t i = 0; i < plan.size(); ++i) {
        if (!usesMiscPosition(plan[i])) continue;
        for (const int position : plan[i].positions) {
            if (used.insert(position).second) miscPositions[i].push_back(position);
        }
    }

    std::size_t index = 0;
    for (const auto& group : source) {
        for (const auto& button : group.buttons) {
            auto item = button;
            if (!item.icon.empty() && !iconIsKnown(model, item.icon)) {
                add(report, MigrationKind::Icon, item.icon, MigrationOutcome::Reported,
                    "the target family does not know this icon", true);
                item.icon.clear();
            }

            const auto* place = button.name.empty() ? nullptr : &plan[index];
            const auto* preferred = place ? &miscPositions[index++] : nullptr;
            if (place && !place->warning.empty()) {
                add(report, MigrationKind::Button, button.name, MigrationOutcome::Reported,
                    place->warning, true);
                appendButton(target, group.name, std::move(item));
                continue;
            }
            if (place && place->physical) {
                item.name = place->name;
                add(report, MigrationKind::Button, button.name, MigrationOutcome::Carried,
                    "physical key of the target model");
                appendButton(target, "HardButtons", std::move(item));
                continue;
            }
            if (place && namedActivityScreens) {
                // Клетка, у которой профиль называет физическую клавишу (`button`), нажимается
                // клавишей на корпусе. Настоящий config 1100 (skin 63) пишет такие кнопки именем
                // клавиши внутри группы страницы; без имени кнопка становится рисуемой клеткой,
                // и нажатие клавиши ничего не делает (проверка 30.11).
                if (!place->physicalKey.empty()) {
                    item.name = place->physicalKey;
                    sideKeys.push_back(item);
                    add(report, MigrationKind::Button, button.name, MigrationOutcome::Converted,
                        std::string("screen: side key ") + place->physicalKey);
                    continue;
                }
                if (const char* screenGroup = namedActivityGroup(*place)) {
                    item.name = place->name;
                    appendButton(target, screenGroup, std::move(item));
                    add(report, MigrationKind::Button, button.name, MigrationOutcome::Converted,
                        std::string("screen: named button in ") + screenGroup);
                    continue;
                }
            }

            std::vector<int> positions;
            if (preferred && !preferred->empty()) {
                positions = *preferred;
            } else {
                const int free = firstFreePlace(used);
                used.insert(free);
                positions.push_back(free);
            }

            item.name.clear();
            if (item.label.empty() && place) item.label = place->name;
            std::string reason = positions.size() == 1 ? "screen: placed at position "
                                                      : "screen: placed at positions ";
            for (std::size_t i = 0; i < positions.size(); ++i) {
                item.position = positions[i];
                // `HardButtons` — группа физических клавиш: позиционной кнопки там нет, кнопка
                // без имени экрана пишется в группу страницы.
                const char* page = namedActivityScreens && group.name != "HardButtons"
                    ? group.name.c_str()
                    : "Misc";
                appendButton(target, page, item);
                if (i != 0) reason += ", ";
                reason += std::to_string(item.position);
            }
            const auto& name = place ? button.name
                                     : (button.label.empty() ? button.actionId : button.label);
            add(report, MigrationKind::Button, name, MigrationOutcome::Converted, reason);
        }
    }

    // Назначение боковой клавиши у активности одно, а страниц у активности несколько:
    // config 1100 (skin 63) пишет её первой кнопкой в каждой группе страницы, где есть
    // кнопки. `HardButtons` — группа физических клавиш без клеток экрана, там её нет.
    if (sideKeys.empty()) return;
    if (target.empty()) appendButton(target, "Misc", sideKeys.front());
    for (auto& group : target) {
        if (group.name == "HardButtons") continue;
        for (const auto& key : sideKeys) {
            if (std::ranges::find(group.buttons, key.name, &model::Button::name) !=
                group.buttons.end()) {
                continue;
            }
            group.buttons.insert(group.buttons.begin(), key);
        }
    }
}

// Кнопка в форме целевого семейства: физическая клавиша — имя без позиции (так пишет
// 1100), экранная кнопка — подпись, значок и позиция ячейки.
void appendMigratedButton(pugi::xml_node group, const model::Button& button) {
    pugi::xml_node node = group.append_child("Button");
    const bool physical = !button.name.empty();
    if (physical) {
        node.append_attribute("name") = button.name.c_str();
    }
    detail::appendText(node, "Label", button.label);
    if (!button.icon.empty()) {
        detail::appendText(node, "Icon", button.icon);
    }
    if (!physical) {
        detail::appendText(node, "Position", std::to_string(button.position));
    }
    detail::appendText(node, "ActionId", button.actionId);
}

/// Один шаг действия: Target, Operation и параметры в порядке файла.
void appendActionStep(pugi::xml_node parent, const model::ActionStep& step) {
    pugi::xml_node action = parent.append_child("Action");
    detail::appendText(action, "Target", step.target);
    pugi::xml_node operation = action.append_child("Operation");
    detail::appendText(operation, "Name", step.operation);
    for (const auto& [name, value] : step.parameters) {
        pugi::xml_node parameter = operation.append_child("Parameter");
        parameter.append_attribute("name") = name.c_str();
        parameter.text() = value.c_str();
    }
}

void appendMigratedGroup(pugi::xml_node owner, const model::ControlGroup& group) {
    pugi::xml_node node = owner.append_child("ControlGroup");
    node.append_attribute("name") = group.name.c_str();
    for (const auto& button : group.buttons) {
        appendMigratedButton(node, button);
    }
}

} // namespace

MigratedModel migrateModel(const model::RemoteConfig& source, const ModelInfo& targetModel,
                           const ModelKeys& targetKeys, std::span<const ScreenCell> deviceCells,
                           std::span<const ScreenCell> activityCells,
                           std::span<const MigratedDeviceCommands> commands) {
    MigratedModel result;

    for (const auto& device : source.devices) {
        model::Device out;
        out.id = device.id;
        out.type = device.type;
        out.manufacturer = device.manufacturer;
        out.model = device.model;
        out.label = device.label;
        out.inputs = device.inputs;
        out.states = device.states;
        out.properties = device.properties;
        out.timing = device.timing;
        out.controllerId = device.controllerId;
        out.numeric = device.numeric;
        out.powerControlled = device.powerControlled;
        out.notSent = device.notSent;

        const MigratedDeviceCommands* mapped = nullptr;
        for (const auto& entry : commands) {
            if (entry.deviceId == device.id) {
                mapped = &entry;
                break;
            }
        }

        for (const auto& command : device.commands) {
            if (irStorageOf(targetModel.architecture) == IrStorage::ProtocolCode) {
                out.commands.push_back(command);
                add(result.report, MigrationKind::Command, command.name,
                    command.press ? MigrationOutcome::Converted : MigrationOutcome::Carried,
                    command.press ? "device recording selected for protocol conversion"
                                  : "native protocol and code retained");
                continue;
            }
            model::Command outCommand;
            outCommand.name = command.name;
            outCommand.transport = command.transport;
            outCommand.controllerId = command.controllerId;
            if (mapped != nullptr) {
                for (const auto& migrated : mapped->commands) {
                    if (migrated.name != command.name) {
                        continue;
                    }
                    outCommand.press = migrated.press;
                    outCommand.hold = migrated.hold;
                    if (!migrated.press || (command.hold && !migrated.hold)) {
                        add(result.report, MigrationKind::Command, command.name,
                            MigrationOutcome::Reported,
                            migrated.warning().empty() ? "the command has no sequence to carry"
                                                       : migrated.warning(),
                            true);
                    } else {
                        add(result.report, MigrationKind::Command, command.name,
                            MigrationOutcome::Carried, "target sequence references");
                    }
                }
            } else {
                add(result.report, MigrationKind::Command, command.name, MigrationOutcome::Reported,
                    "the command was not passed to the IR migration", true);
            }
            out.commands.push_back(std::move(outCommand));
        }

        add(result.report, MigrationKind::Device, device.label, MigrationOutcome::Carried,
            "carried as recorded");
        migrateButtons(result.report, targetModel, targetKeys, "devices", deviceCells,
                       device.controlGroups, out.controlGroups);
        result.target.devices.push_back(std::move(out));
    }

    for (const auto& activity : source.activities) {
        model::Activity out;
        out.id = activity.id;
        out.type = activity.type;
        out.label = activity.label;
        out.roles = activity.roles;
        out.powerOn = activity.powerOn;
        out.powerOff = activity.powerOff;
        out.inputs = activity.inputs;
        out.properties = activity.properties;
        out.steps = activity.steps;
        out.notSent = activity.notSent;

        migrateButtons(result.report, targetModel, targetKeys, "activity", activityCells,
                       activity.controlGroups, out.controlGroups);
        const auto pages = pagePropertyReason(targetModel, out.controlGroups, out.properties);
        add(result.report, MigrationKind::Activity, activity.label,
            pages.empty() ? MigrationOutcome::Carried : MigrationOutcome::Converted,
            pages.empty() ? "carried as recorded" : pages);
        result.target.activities.push_back(std::move(out));
    }

    return result;
}

std::string migratedModelXml(const MigratedModel& migrated, const ModelInfo& targetModel) {
    using detail::appendCommandData;
    using detail::appendProperty;
    using detail::appendSetValue;
    using detail::appendText;
    using detail::transportName;
    const IrStorage storage = irStorageOf(targetModel.architecture);

    pugi::xml_document document;
    pugi::xml_node root = document.append_child("Root");
    // Только версия: свойства файла пульта (LastUpdated и другие) модель не хранит.
    appendProperty(root.append_child("Properties"), "version", "1.0");

    for (const auto& device : migrated.target.devices) {
        pugi::xml_node node = root.append_child("Device");
        if (device.notSent) node.append_child(pugi::node_comment).set_value(model::kNotSentMarker);
        appendText(node, "Id", device.id);
        appendText(node, "Type", device.type);
        appendText(node, "Manufacturer", device.manufacturer);
        appendText(node, "Model", device.model);
        // Device Sequence хранит контроллер у устройства, Protocol Code — нет: в файле 1100
        // <ControllerId> есть у каждого устройства, в файле 900 его нет.
        if (storage == IrStorage::DeviceSequence) {
            // Источник семейства Protocol Code контроллера не называет: пишется id
            // единственного контроллера цели — в настоящем файле 1100 он 0.
            appendText(node, "ControllerId", std::to_string(device.controllerId.value_or(0)));
        }
        if (!device.properties.empty()) {
            pugi::xml_node properties = node.append_child("Properties");
            for (const auto& [name, value] : device.properties) {
                appendProperty(properties, name.c_str(), value);
            }
        }
        pugi::xml_node presentation = node.append_child("Presentation");
        appendText(presentation, "Label", device.label);
        for (const auto& group : device.controlGroups) {
            appendMigratedGroup(presentation, group);
        }
        if (!device.states.empty() || !device.inputs.empty()) {
            pugi::xml_node states = node.append_child("States");
            bool hasInputState = false;
            for (const auto& state : device.states) {
                hasInputState = hasInputState || state.id == "Input";
                pugi::xml_node item = states.append_child("State");
                appendText(item, "Id", state.id);
                for (const auto& value : state.values) {
                    appendText(item, "Value", value);
                }
                if (state.delayMs) {
                    appendText(item, "Delay", std::to_string(*state.delayMs));
                }
                // Группы действий состояния — в порядке файла; шаг остаётся той же
                // командой того же устройства, потому что id и имена не меняются.
                for (const auto& group : state.groups) {
                    pugi::xml_node actions = item.append_child(group.name.c_str());
                    for (const auto& action : group.actions) {
                        pugi::xml_node entry = action.kind.empty()
                            ? actions : actions.append_child(action.kind.c_str());
                        for (const auto& step : action.steps) {
                            appendActionStep(entry, step);
                        }
                        if (!action.value.empty()) {
                            appendText(entry, "Name", action.value);
                        }
                    }
                }
            }
            // Модель без состояний (собранные в программе устройства) сохраняет вход
            // списком значений: его пишет прежний путь.
            if (!hasInputState && !device.inputs.empty()) {
                pugi::xml_node state = states.append_child("State");
                appendText(state, "Id", "Input");
                for (const auto& input : device.inputs) {
                    appendText(state, "Value", input);
                }
            }
        }
        // Цифровая клавиатура — после States, как в файле 1100.
        if (device.numeric) {
            pugi::xml_node numeric = node.append_child("Numeric");
            appendText(numeric, "FixedDigits", std::to_string(device.numeric->fixedDigits));
            for (const auto& section : device.numeric->sections) {
                pugi::xml_node block = numeric.append_child(section.c_str());
                for (const auto& [name, key] : device.numeric->keys) {
                    if (name != section) {
                        continue;
                    }
                    pugi::xml_node digit = block.append_child("Digit");
                    digit.append_attribute("value") = key.value;
                    appendActionStep(digit, key.step);
                }
            }
        }
        pugi::xml_node commands = node.append_child("Commands");
        // Паузы пишутся перед командами, как в файле пульта.
        if (!device.timing.empty()) {
            pugi::xml_node timing = commands.append_child("Properties");
            for (const auto& [name, value] : device.timing) {
                appendProperty(timing, name.c_str(), value);
            }
        }
        for (const auto& command : device.commands) {
            pugi::xml_node item = commands.append_child("Command");
            appendText(item, "Name", command.name);
            appendCommandData(item, command, storage);
            // Ir пульт не пишет: транспорт есть только у других каналов.
            if (command.transport != model::Transport::Ir) {
                appendText(item, "Transport", transportName(command.transport));
            }
        }
    }

    for (const auto& activity : migrated.target.activities) {
        pugi::xml_node node = root.append_child("Activity");
        if (activity.notSent) node.append_child(pugi::node_comment).set_value(model::kNotSentMarker);
        appendText(node, "Id", activity.id);
        appendText(node, "Type", activity.type);
        if (!activity.properties.empty()) {
            pugi::xml_node properties = node.append_child("Properties");
            for (const auto& [name, value] : activity.properties) {
                appendProperty(properties, name.c_str(), value);
            }
        }
        pugi::xml_node presentation = node.append_child("Presentation");
        appendText(presentation, "Label", activity.label);
        for (const auto& group : activity.controlGroups) {
            appendMigratedGroup(presentation, group);
        }
        pugi::xml_node enter = node.append_child("EnterActions");
        if (!activity.steps.empty()) {
            // Шаги переносятся как записано: на новом пульте активность делает то же,
            // а не только переключает вход.
            for (const auto& step : activity.steps) {
                appendActionStep(enter, step);
            }
        } else {
            // Модель, собранная в программе, хранит только входы: их пишет прежний путь.
            for (const auto& [deviceId, input] : activity.inputs) {
                appendSetValue(enter, deviceId, "Input", input);
            }
        }
        for (const auto& role : activity.roles) {
            pugi::xml_node item = node.append_child("Role");
            appendText(item, "Name", role.name);
            appendText(item, "DeviceId", role.deviceId);
            // Пустой <Presentation> — как в файле пульта у каждой роли.
            item.append_child("Presentation");
        }
        pugi::xml_node power = node.append_child("Power");
        for (const auto& id : activity.powerOn) {
            appendText(power, "On", id);
        }
        for (const auto& id : activity.powerOff) {
            appendText(power, "Off", id);
        }
    }
    return detail::saveDom(document);
}

} // namespace harmony
