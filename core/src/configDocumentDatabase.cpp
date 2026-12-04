/**
 * @file configDocumentDatabase.cpp
 * @brief Устройство из базы ИК-кодов Logitech → устройство конфигурации.
 *
 * Как у программы Logitech: команды, кнопки по типам команд, описание
 * питания (State Power) и входов (State Input). Команды — протоколом в
 * IrProto.bin (ProtocolLibrary::compile): пульт сам шлёт кадры повтора и
 * переключает бит-переключатель. Что так не записать — сырым сигналом в SsIr.bin.
 */

#include "configDocumentImpl.h"
#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/ir/nativeProtocol.h"
#include "harmony/core/irdb/irDatabase.h"
#include "harmony/core/remoteFamily.h"

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <set>

namespace harmony {

namespace {

/// Аппаратная кнопка пульта → типы команд базы по убыванию предпочтения.
const std::vector<std::pair<const char*, std::vector<const char*>>>& hardKeyTypes() {
    static const std::vector<std::pair<const char*, std::vector<const char*>>> keys = {
        {"Menu", {"Menu", "Setup"}},
        {"Exit", {"Exit", "Return", "Cancel"}},
        {"UpArrow", {"PageUp"}},
        {"DownArrow", {"PageDown"}},
        {"Info", {"Info", "Display"}},
        {"Guide", {"Guide", "TopMenu"}},
        {"Red", {"Red"}},
        {"Green", {"Green"}},
        {"Yellow", {"Yellow"}},
        {"Blue", {"Blue"}},
        {"VolumeUp", {"VolumeUp"}},
        {"VolumeDown", {"VolumeDown"}},
        {"DirectionLeft", {"DirectionLeft"}},
        {"DirectionUp", {"DirectionUp"}},
        {"DirectionRight", {"DirectionRight"}},
        {"DirectionDown", {"DirectionDown"}},
        {"Select", {"Select"}},
        {"ChannelUp", {"ChannelUp", "NextPreset"}},
        {"ChannelDown", {"ChannelDown", "PrevPreset"}},
        {"VolumeMute", {"Mute"}},
        {"PrevChannel", {"PrevChannel"}},
        {"Rewind", {"Rewind"}},
        {"SkipBack", {"SkipBackward"}},
        {"Record", {"Record"}},
        {"Play", {"Play"}},
        {"Pause", {"Pause"}},
        {"FastForward", {"FastForward"}},
        {"SkipForward", {"SkipForward"}},
        {"Stop", {"Stop"}},
        {"Number1", {"Number1"}},
        {"Number2", {"Number2"}},
        {"Number3", {"Number3"}},
        {"Number4", {"Number4"}},
        {"Number5", {"Number5"}},
        {"Number6", {"Number6"}},
        {"Number7", {"Number7"}},
        {"Number8", {"Number8"}},
        {"Number9", {"Number9"}},
        {"NumberPlus", {"Star", "Greater10"}},
        {"Number0", {"Number0"}},
        {"NumberEnter", {"NumberEnter"}},
    };
    return keys;
}

/// Типы устройств, которые показывают картинку (свойство IsDisplayDevice).
bool isDisplay(std::string_view type) {
    return type == "Television" || type == "Projector" || type == "Monitor" || type == "TvDvd" ||
           type == "TvDvdVcr" || type == "TvHdd" || type == "TvVcr";
}

/// Можно ли выполнить шаги: все команды перенесены, состояния — из тех, что описываются.
bool usable(const std::vector<irdb::DbAction>& steps, const std::set<std::string>& commands,
            const std::set<std::string>& states) {
    if (steps.empty()) {
        return false;
    }
    return std::ranges::all_of(steps, [&](const irdb::DbAction& step) {
        switch (step.kind) {
        case irdb::DbAction::Kind::Press:
            return commands.contains(step.command);
        case irdb::DbAction::Kind::Delay:
            return true;
        case irdb::DbAction::Kind::State:
            return states.contains(step.stateName);
        }
        return false;
    });
}

/// Шаг «отправить команду устройству».
model::ActionStep sendCommandStep(const std::string& deviceId, const std::string& command) {
    return {.target = "Device",
            .operation = "SendCommand",
            .parameters = {{"DeviceId", deviceId}, {"Command", command}, {"Modifier", "Press"}}};
}

/// Шаги базы → действия пульта (SendCommand, SendDelay, SetValue).
std::vector<model::ActionStep> actionSteps(const std::string& deviceId,
                                          const std::vector<irdb::DbAction>& steps) {
    std::vector<model::ActionStep> result;
    for (const irdb::DbAction& step : steps) {
        switch (step.kind) {
        case irdb::DbAction::Kind::Press:
            result.push_back(sendCommandStep(deviceId, step.command));
            break;
        case irdb::DbAction::Kind::Delay:
            result.push_back({.target = "Device",
                              .operation = "SendDelay",
                              .parameters = {{"DeviceId", deviceId},
                                             {"Delay", std::to_string(std::max(0, step.delayMs))}}});
            break;
        case irdb::DbAction::Kind::State:
            result.push_back({.target = "Device",
                              .operation = "SetValue",
                              .parameters = {{"DeviceId", deviceId},
                                             {"State", step.stateName},
                                             {"Value", step.stateValue}}});
            break;
        }
    }
    return result;
}

/// Состояние с перечислением значений и действиями переходов.
model::DeviceState deviceState(const std::string& id, const std::vector<std::string>& values,
                               int delayMs, std::vector<model::StateActionGroup> groups) {
    return {.id = id, .values = values, .delayMs = std::max(0, delayMs), .groups = std::move(groups)};
}

/// Хеш таблицы протоколов; nullopt — таблицы нет.
Result<std::optional<std::string>> protocolHashOf(const detail::TableFile& irProto) {
    if (!irProto.present || !irProto.table) {
        return std::nullopt;
    }
    auto file = formats::buildIrProto(*irProto.table);
    if (!file) {
        return std::unexpected(std::move(file.error()));
    }
    return formats::protocolHash(*file);
}

} // namespace

Result<DbImportReport> ConfigDocument::importDbDevice(const irdb::DbDevice& source,
                                                      const irdb::ProtocolLibrary& protocols) {
    if (irStorage() == IrStorage::DeviceSequence) {
        return detail::sequenceEditError();
    }
    DbImportReport report;

    // Команды — заранее: без них переносить нечего. Протоколом (IrProto.bin), как у
    // Logitech, если получилось; иначе сигналом (SsIr.bin).
    struct Converted {
        const irdb::DbCommand* command;
        formats::Bytes entry;                    ///< Сырой сигнал (запасной путь)
        std::optional<ir::NativeCommand> native; ///< Протокол и код
    };
    std::vector<Converted> converted;
    std::set<std::string> names;
    for (const irdb::DbCommand& command : source.commands) {
        if (!names.insert(command.name).second) {
            continue; // одинаковые имена: берётся первая команда
        }
        auto signal = protocols.render(command);
        if (!signal) {
            report.skipped.push_back(command.name + ": " + signal.error().message);
            continue;
        }
        auto native = protocols.compile(command);
        converted.push_back({&command, ir::encodeRawEntry(*signal),
                             native ? std::optional(std::move(*native)) : std::nullopt});
    }
    if (converted.empty()) {
        return makeError(ErrorCode::Unsupported,
                         "none of the device's commands could be converted");
    }
    std::set<std::string> available;
    for (const Converted& item : converted) {
        available.insert(item.command->name);
    }

    const std::string type = irdb::deviceTypeName(source.deviceType);
    const std::string rawType = type == "Unknown" ? "SetTopBox" : type;
    const std::string deviceType(formats::firmwareDeviceType(rawType));
    const std::string id = detail::uniqueId(impl_->model);
    const std::string label =
        detail::uniqueLabel(impl_->model, source.manufacturer + " " + source.model);

    // Питание: отдельные команды → Off/On; переключатель (или одинаковые) → «следующее».
    const bool samePowerCommand = source.powerOn == source.powerOff;
    const auto& toggleSteps = source.powerToggle.empty() ? source.powerOn : source.powerToggle;
    const bool discretePower = source.powerType == 1 && !samePowerCommand &&
                               usable(source.powerOn, available, {}) &&
                               usable(source.powerOff, available, {});
    const bool togglePower = !discretePower && (source.powerType == 1 || source.powerType == 2) &&
                             usable(toggleSteps, available, {});
    // Входы: прямой выбор, если у каждого входа есть свои действия; иначе перебор.
    const std::set<std::string> powerState = {"Power"};
    const bool discreteInputs =
        !source.inputs.empty() && std::ranges::all_of(source.inputs, [&](const auto& input) {
            return usable(input.actions, available, powerState);
        });
    const bool relativeInputs = !discreteInputs && source.inputs.size() > 1 &&
                                usable(source.inputNext, available, powerState);

    // Кнопки: аппаратные — по типам команд, остальные команды — на экран (питание и входы первыми).
    std::vector<std::pair<const char*, const irdb::DbCommand*>> hardButtons;
    std::set<const irdb::DbCommand*> onHardKey;
    for (const auto& [key, types] : hardKeyTypes()) {
        const irdb::DbCommand* found = nullptr;
        for (const char* wanted : types) {
            for (const Converted& item : converted) {
                if (item.command->type == wanted && !onHardKey.contains(item.command)) {
                    found = item.command;
                    break;
                }
            }
            if (found != nullptr) {
                break;
            }
        }
        if (found != nullptr) {
            hardButtons.emplace_back(key, found);
            onHardKey.insert(found);
        }
    }
    auto rank = [](const irdb::DbCommand* command) {
        if (command->type.starts_with("Power") || command->name.starts_with("Power")) {
            return 0;
        }
        if (command->type.starts_with("Input") || command->name.starts_with("Input")) {
            return 1;
        }
        return 2;
    };
    std::vector<const irdb::DbCommand*> softButtons;
    for (const Converted& item : converted) {
        if (!onHardKey.contains(item.command)) {
            softButtons.push_back(item.command);
        }
    }
    std::ranges::stable_sort(softButtons, {}, rank);

    // Всё — одной правкой: модель и таблицы меняются вместе или не меняются вовсе.
    auto added = detail::mutateModelWithIr(
        *impl_, [&](model::RemoteConfig& config, detail::IrData& ir) -> Result<void> {
            model::Device device;
            device.id = id;
            device.type = deviceType;
            device.manufacturer = source.manufacturer;
            device.model = source.model;
            device.label = label;
            device.properties = {{"AlwaysOn", "false"}, {"ManualPower", "true"}};
            // Паузы между нажатиями — как у устройств из базы Logitech.
            device.timing = {{"PressPreSilence", "500"},
                             {"PressInterKey", "100"},
                             {"HoldPreSilence", "50"},
                             {"HoldInterKey", "100"}};

            // Команды: протоколом в IrProto.bin; не вышло или таблица полна — сигналом в SsIr.bin.
            bool protocolsChanged = false;
            for (const Converted& item : converted) {
                model::Command command;
                command.name = item.command->name;
                if (item.native) {
                    if (const auto stored = detail::tryInternProtocol(ir, item.native->protocol)) {
                        command.protocol = static_cast<int>(stored->index);
                        command.code =
                            ir::codeText(item.native->code, static_cast<unsigned>(stored->index));
                        protocolsChanged = protocolsChanged || stored->added;
                        ++report.protocolCommands;
                        device.commands.push_back(std::move(command));
                        continue;
                    }
                }
                const auto index = detail::internRawCode(ir, item.entry);
                if (!index) {
                    return std::unexpected(std::move(index.error()));
                }
                command.protocol = -1;
                command.code = detail::rawCode(*index);
                device.commands.push_back(std::move(command));
            }
            if (protocolsChanged) {
                auto hash = protocolHashOf(ir.irProto);
                if (!hash) {
                    return std::unexpected(std::move(hash.error()));
                }
                if (*hash) {
                    config.protocolsHash = std::move(**hash);
                }
            }

            if (discretePower || togglePower) {
                std::vector<model::StateActionGroup> groups;
                if (discretePower) {
                    groups.push_back(model::StateActionGroup{
                        .name = "DiscreteActions",
                        .actions = {model::StateAction{.kind = "SetAction",
                                                       .value = "Off",
                                                       .steps = actionSteps(id, source.powerOff)},
                                    model::StateAction{.kind = "SetAction",
                                                       .value = "On",
                                                       .steps = actionSteps(id, source.powerOn)}}});
                } else {
                    groups.push_back(model::StateActionGroup{
                        .name = "RelativeActions",
                        .actions = {model::StateAction{.kind = "NextAction",
                                                       .value = "",
                                                       .steps = actionSteps(id, toggleSteps)}}});
                }
                device.states.push_back(
                    deviceState("Power", {"Off", "On"}, source.powerOnDelayMs, std::move(groups)));
                device.powerControlled = true;

                // «Выключить всё» выключает и это устройство.
                for (auto& property : device.properties) {
                    if (property.first == "ManualPower") {
                        property.second = "false";
                    }
                }
                for (auto& activity : config.activities) {
                    if (activity.type != "PowerOff") {
                        continue;
                    }
                    activity.steps.push_back({.target = "Device",
                                              .operation = "SetValue",
                                              .parameters = {{"DeviceId", id},
                                                             {"State", "Power"},
                                                             {"Value", "Off"}}});
                }
            }

            // Экранные кнопки — перед аппаратными, как в файле.
            if (!softButtons.empty()) {
                model::ControlGroup group;
                group.name = "Misc";
                for (std::size_t i = 0; i < softButtons.size(); ++i) {
                    group.buttons.push_back({.name = "",
                                             .label = softButtons[i]->name,
                                             .icon = "",
                                             .position = static_cast<int>(i),
                                             .actionId = id + "_" + softButtons[i]->name + "_Hold"});
                }
                device.controlGroups.push_back(std::move(group));
            }
            if (!hardButtons.empty()) {
                model::ControlGroup group;
                group.name = "HardButtons";
                for (const auto& [key, command] : hardButtons) {
                    group.buttons.push_back(
                        {.name = key, .label = "", .icon = "", .actionId = id + "_" + command->name + "_Hold"});
                }
                device.controlGroups.push_back(std::move(group));
            }

            if (discreteInputs || relativeInputs) {
                std::vector<std::string> values;
                for (const auto& input : source.inputs) {
                    values.push_back(input.name);
                }
                std::vector<model::StateActionGroup> groups;
                if (discreteInputs) {
                    std::vector<model::StateAction> actions;
                    for (const auto& input : source.inputs) {
                        actions.push_back({.kind = "SetAction",
                                           .value = input.name,
                                           .steps = actionSteps(id, input.actions)});
                    }
                    groups.push_back({"DiscreteActions", std::move(actions)});
                } else {
                    std::vector<model::StateAction> actions;
                    actions.push_back(
                        {.kind = "NextAction", .value = "", .steps = actionSteps(id, source.inputNext)});
                    if (usable(source.inputPrev, available, powerState)) {
                        actions.push_back(
                            {.kind = "PrevAction", .value = "", .steps = actionSteps(id, source.inputPrev)});
                    }
                    groups.push_back({"RelativeActions", std::move(actions)});
                }
                device.states.push_back(
                    deviceState("Input", values, source.inputDelayMs, std::move(groups)));
                device.inputs = values;
            }

            if (isDisplay(device.type)) {
                device.properties.emplace_back("IsDisplayDevice", "true");
            }
            config.devices.push_back(std::move(device));
            return {};
        });
    if (!added) {
        return std::unexpected(std::move(added.error()));
    }
    report.deviceId = id;
    report.commands = static_cast<int>(converted.size());
    report.power = discretePower || togglePower;
    report.inputs = discreteInputs || relativeInputs;
    report.hardButtons = static_cast<int>(hardButtons.size());
    report.softButtons = static_cast<int>(softButtons.size());

    return report;
}

namespace {

/// Команда хаба с вычисленными ИК-данными, готовая к записи.
struct ResolvedCommand {
    std::string deviceId;
    std::string command;
    std::optional<ir::NativeCommand> native; ///< Протоколом
    formats::Bytes entry;                    ///< Сигналом (запасной путь)
    bool fromDatabase = false;               ///< Код подобран из базы, а не прочитан с хаба
};

/**
 * @brief Одной правкой записывает коды в команды.
 *
 * Протоколом в IrProto.bin; если не вышло или таблица полна — сигналом в SsIr.bin.
 * @param impl Содержимое документа.
 * @param resolved Команды с готовыми ИК-данными.
 * @param report [in,out] Счётчики asProtocol и asSignal увеличиваются по ходу записи.
 * @return ErrorCode::Format — в SsIr.bin нет места; при ошибке документ не меняется.
 */
Result<void> writeResolved(ConfigDocument::Impl& impl, const std::vector<ResolvedCommand>& resolved,
                           HubCodesReport& report) {
    return detail::mutateModelWithIr(
        impl, [&](model::RemoteConfig& config, detail::IrData& ir) -> Result<void> {
            bool protocolsChanged = false;
            for (const ResolvedCommand& item : resolved) {
                model::Device* device = config.findDevice(item.deviceId);
                if (device == nullptr) {
                    continue; // устройства уже нет — прежний пустой узел тоже ничего не менял
                }
                model::Command* found = nullptr;
                for (auto& command : device->commands) {
                    if (command.name == item.command) {
                        found = &command;
                        break;
                    }
                }
                if (found == nullptr) {
                    device->commands.push_back(model::Command{});
                    device->commands.back().name = item.command;
                    found = &device->commands.back();
                }
                // Новый код делает команду обычной ИК-командой: прежний сигнал, канал хаба и
                // пометка «код из базы» убираются; Native остаётся исходной записью хаба.
                found->protocol = 0;
                found->code.clear();
                found->transport = model::Transport::Ir;
                found->fromDatabase = item.fromDatabase;
                if (item.native) {
                    if (const auto stored = detail::tryInternProtocol(ir, item.native->protocol)) {
                        found->protocol = static_cast<int>(stored->index);
                        found->code =
                            ir::codeText(item.native->code, static_cast<unsigned>(stored->index));
                        protocolsChanged = protocolsChanged || stored->added;
                        ++report.asProtocol;
                        continue;
                    }
                }
                const auto index = detail::internRawCode(ir, item.entry);
                if (!index) {
                    return std::unexpected(std::move(index.error()));
                }
                found->protocol = -1;
                found->code = detail::rawCode(*index);
                ++report.asSignal;
            }
            if (protocolsChanged) {
                auto hash = protocolHashOf(ir.irProto);
                if (!hash) {
                    return std::unexpected(std::move(hash.error()));
                }
                if (*hash) {
                    config.protocolsHash = std::move(**hash);
                }
            }
            return {};
        });
}

/**
 * @brief Строка в нижнем регистре (для сравнения имён команд без учёта регистра).
 * @param text Исходная строка.
 * @return Строка, где ASCII-буквы приведены к нижнему регистру.
 */
std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

} // namespace

Result<HubCodesReport> ConfigDocument::matchHubDevice(const std::string& deviceId, const irdb::DbDevice& source,
                                                      const irdb::ProtocolLibrary& protocols) {
    if (irStorage() == IrStorage::DeviceSequence) {
        return detail::sequenceEditError();
    }
    HubCodesReport report;
    const model::Device* target = impl_->model.findDevice(deviceId);
    if (target == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    std::map<std::string, const irdb::DbCommand*> byName; // первая команда с таким именем
    for (const irdb::DbCommand& command : source.commands) {
        byName.emplace(lowered(command.name), &command);
    }
    std::vector<ResolvedCommand> resolved;
    for (const model::Command& command : target->commands) {
        // Команды, у которых нет ни кода, ни KeyCode (стоковый хаб отдаёт только имена).
        if (!command.code.empty() || !command.native.empty() || command.transport == model::Transport::Bluetooth ||
            command.transport == model::Transport::HomeAssistant || command.transport == model::Transport::Network) {
            continue;
        }
        const std::string where = target->displayName() + "/" + command.name;
        const auto found = byName.find(lowered(command.name));
        if (found == byName.end()) {
            report.skipped.push_back(where + ": not in the database device");
            continue;
        }
        auto signal = protocols.render(*found->second);
        if (!signal) {
            report.skipped.push_back(where + ": " + signal.error().message);
            continue;
        }
        auto native = protocols.compile(*found->second);
        resolved.push_back({deviceId, command.name, native ? std::optional(std::move(*native)) : std::nullopt,
                            ir::encodeRawEntry(*signal), true});
    }
    if (resolved.empty()) {
        return report;
    }
    if (auto written = writeResolved(*impl_, resolved, report); !written) {
        return std::unexpected(std::move(written.error()));
    }
    return report;
}

Result<HubCodesReport> ConfigDocument::resolveHubCodes(const irdb::ProtocolLibrary& protocols) {
    if (irStorage() == IrStorage::DeviceSequence) {
        return detail::sequenceEditError();
    }
    HubCodesReport report;

    // Сначала всё считаем (медленно, документ не трогаем), потом одной правкой записываем.
    std::vector<ResolvedCommand> resolved;
    for (const model::Device& device : impl_->model.devices) {
        for (const model::Command& command : device.commands) {
            // Только ИК-команды хаба, у которых ещё нет кода 900.
            if (command.transport != model::Transport::Ir || command.native.empty() ||
                !command.code.empty()) {
                continue;
            }
            const std::string where = device.displayName() + "/" + command.name;
            irdb::DbCommand source;
            source.name = command.name;
            source.keyCode = command.native;
            auto signal = protocols.render(source);
            if (!signal) {
                report.skipped.push_back(where + ": " + signal.error().message);
                continue;
            }
            auto native = protocols.compile(source);
            resolved.push_back({device.id, command.name,
                                native ? std::optional(std::move(*native)) : std::nullopt,
                                ir::encodeRawEntry(*signal)});
        }
    }
    if (resolved.empty()) {
        return report;
    }

    auto changed = writeResolved(*impl_, resolved, report);
    if (!changed) {
        return std::unexpected(std::move(changed.error()));
    }
    return report;
}

} // namespace harmony
