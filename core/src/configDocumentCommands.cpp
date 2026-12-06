/**
 * @file configDocumentCommands.cpp
 * @brief Команды устройства: новое устройство, выученные команды, описание питания.
 *
 * Команда с выученным сигналом:
 * @code
 *   <Command><Name>PowerOn</Name><Data><Protocol>-1</Protocol><Code>0xFFFF0300</Code></Data></Command>
 * @endcode
 * Протокол -1 — «сырой» код, третий байт кода — номер записи в SsIr.bin.
 *
 * Питание (State Power): при отдельных командах — DiscreteActions с SetAction
 * «Off»/«On», при одной кнопке — RelativeActions/NextAction с PowerToggle.
 */

#include "actionLists.h"
#include "configDocumentImpl.h"
#include "harmony/core/formats/userConfiguration.h"
#include "harmony/core/ir/carrierVm.h"
#include "harmony/core/ir/irEncode.h"
#include "harmony/core/ir/irProtocol.h"
#include "harmony/core/ir/nativeProtocol.h"
#include <nlohmann/json.hpp>
#include "harmony/core/macro.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteFamily.h"
#include "harmony/core/remoteProfile.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <random>
#include <set>
#include <span>

namespace harmony {

namespace {

using formats::firmwareDeviceType;
using detail::modelParameter;
using detail::sendCommandStep;
using detail::syncDeviceFields;
using detail::updateModelProtocolHash;

constexpr const char* kSoftGroup = "Misc";
constexpr const char* kHardGroup = "HardButtons";

/// Экранная группа кнопок; создаётся, если её нет (экранные — перед аппаратными).
model::ControlGroup& softGroup(std::vector<model::ControlGroup>& groups) {
    auto found = std::ranges::find(groups, kSoftGroup, &model::ControlGroup::name);
    if (found != groups.end()) {
        return *found;
    }
    auto hard = std::ranges::find(groups, kHardGroup, &model::ControlGroup::name);
    if (hard != groups.end()) {
        return *groups.insert(hard, model::ControlGroup{kSoftGroup, {}});
    }
    return *groups.insert(groups.end(), model::ControlGroup{kSoftGroup, {}});
}

/// Команда по имени; нет — добавляется в конец. Новый ИК-код делает команду обычной ИК-командой:
/// канал хаба (Bluetooth, сеть) и пометка «код из базы» к нему уже не относятся; `native` остаётся.
model::Command& upsertCommand(model::Device& device, const std::string& name) {
    for (auto& command : device.commands) {
        if (command.name == name) {
            command.transport = model::Transport::Ir;
            command.fromDatabase = false;
            return command;
        }
    }
    model::Command created;
    created.name = name;
    device.commands.push_back(std::move(created));
    return device.commands.back();
}

/**
 * @brief Находит запись Device Sequence по ссылке команды.
 * @param file Разобранный SsIr.bin.
 * @param ref Ссылка из <Press> или <Hold>.
 * @param commandName Имя команды — для сообщения.
 * @param hold true — <Hold> (для сообщения).
 * @return Запись; ErrorCode::Format — таблицы нет или индекс вне её.
 */
Result<const formats::SsirSequence*> resolveSequence(const detail::SequenceFile& file,
                                                     const model::SequenceRef& ref,
                                                     const std::string& commandName, bool hold) {
    if (!file.present) {
        return makeError(ErrorCode::Format, "SsIr.bin is missing: Device Sequence commands need the signal table "
                                           "from the original remote backup");
    }
    if (file.error) {
        return std::unexpected(*file.error);
    }
    if (!file.table) {
        return makeError(ErrorCode::Format, "SsIr.bin is not a Device Sequence table");
    }
    const auto& devices = file.table->devices;
    if (ref.device < 0 || static_cast<std::size_t>(ref.device) >= devices.size()) {
        return makeError(ErrorCode::Format,
                         hold ? "hold of command “%1” names device %2, but SsIr.bin has %3 device tables"
                              : "press of command “%1” names device %2, but SsIr.bin has %3 device tables",
                         {commandName, std::to_string(ref.device), std::to_string(devices.size())});
    }
    const auto& sequences = devices[static_cast<std::size_t>(ref.device)];
    if (ref.sequence < 0 || static_cast<std::size_t>(ref.sequence) >= sequences.size()) {
        return makeError(ErrorCode::Format,
                         hold ? "hold of command “%1” names sequence %2, but device %3 has %4 sequences"
                              : "press of command “%1” names sequence %2, but device %3 has %4 sequences",
                         {commandName, std::to_string(ref.sequence), std::to_string(ref.device),
                          std::to_string(sequences.size())});
    }
    return &sequences[static_cast<std::size_t>(ref.sequence)];
}

/**
 * @brief Описывает питание устройства, если оно ещё не описано и уже есть нужные команды.
 *
 * Существующее описание не трогается: у перенесённых устройств оно настроено Logitech.
 * Питание — первое состояние, как пишет пульт.
 */
void describePower(model::RemoteConfig& config, model::Device& device, const std::string& deviceId) {
    for (const auto& state : device.states) {
        if (state.id == "Power") {
            return;
        }
    }
    const bool discrete = device.findCommand("PowerOn") != nullptr && device.findCommand("PowerOff") != nullptr;
    const bool toggle = device.findCommand("PowerToggle") != nullptr;
    if (!discrete && !toggle) {
        return;
    }
    model::DeviceState state;
    state.id = "Power";
    state.values = {"Off", "On"};
    // Сколько ждать после включения, прежде чем слать остальное: телевизорам нужно дольше.
    state.delayMs = device.type == "Television" || device.type == "Projector" ? 8000 : 3000;
    if (discrete) {
        model::StateActionGroup actions{"DiscreteActions", {}};
        for (const auto& [value, command] : {std::pair{"Off", "PowerOff"}, std::pair{"On", "PowerOn"}}) {
            model::StateAction set;
            set.kind = "SetAction";
            set.value = value;
            set.steps.push_back(sendCommandStep(deviceId, command));
            actions.actions.push_back(std::move(set));
        }
        state.groups.push_back(std::move(actions));
    } else {
        model::StateActionGroup relative{"RelativeActions", {}};
        model::StateAction next;
        next.kind = "NextAction";
        next.steps.push_back(sendCommandStep(deviceId, "PowerToggle"));
        relative.actions.push_back(std::move(next));
        state.groups.push_back(std::move(relative));
    }
    device.states.insert(device.states.begin(), std::move(state));

    // Теперь пульт управляет питанием сам; «выключить всё» выключает и это устройство.
    syncDeviceFields(device);
    detail::enablePowerOff(config, device, deviceId);
}

/**
 * @brief Понимает ли запись простой разбор (ir::renderProtocol).
 *
 * Он читает символ как два слова и знает только символы 0 и 1. У записей,
 * собранных из базы (символы шире двух слов, шестнадцатеричные алфавиты),
 * он дал бы похожий, но неверный сигнал — их надо исполнять, как пульт.
 */
bool simpleLayout(std::span<const std::uint8_t> entry) {
    if (entry.size() < 7 || entry[0] != 0x01) {
        return false;
    }
    const std::size_t count = entry[6];
    if (entry.size() < 7 + count * 2) {
        return false;
    }
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t at = entry[7 + i * 2] | (static_cast<std::size_t>(entry[8 + i * 2]) << 8);
        if (at + 16 > entry.size()) {
            return false;
        }
        const bool hasData = (entry[at + 10] | entry[at + 11]) != 0;
        if (hasData && (entry[at + 8] > 2 || entry[at + 9] != 2)) {
            return false;
        }
    }
    return true;
}

/**
 * @brief Записывает команду протоколом в IrProto.bin (или заменяет одноимённую).
 * @return false — таблица протоколов не читается или в ней нет места; документ не изменён,
 *         команду надо сохранять сигналом.
 */
bool storeNative(ConfigDocument::Impl& impl, const std::string& deviceId, const std::string& name,
                 const ir::NativeCommand& native) {
    auto stored = detail::mutateModelWithIr(impl, [&](model::RemoteConfig& updated, detail::IrData& ir) -> Result<void> {
        const auto index = detail::internProtocol(ir, native.protocol);
        if (!index) {
            return std::unexpected(std::move(index.error()));
        }
        model::Device* device = updated.findDevice(deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        model::Command& command = upsertCommand(*device, name);
        command.protocol = static_cast<int>(*index);
        command.code = ir::codeText(native.code, static_cast<unsigned>(*index));
        if (auto hashed = detail::updateModelProtocolHash(updated, ir.irProto); !hashed) {
            return hashed;
        }
        if (name == "PowerOn" || name == "PowerOff" || name == "PowerToggle") {
            describePower(updated, *device, deviceId);
        }
        return {};
    });
    return stored.has_value();
}

} // namespace

Result<std::string> ConfigDocument::createDevice(const DeviceDraft& draft) {
    if (draft.label.empty() || draft.type.empty()) {
        return makeError(ErrorCode::Format, "the device must have a name and a type");
    }
    const std::string id = detail::uniqueId(impl_->model);
    auto added = detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Device device;
        device.id = id;
        device.type = firmwareDeviceType(draft.type);
        device.manufacturer = draft.manufacturer;
        device.model = draft.model;
        device.label = draft.label;
        device.properties = {{"AlwaysOn", "false"}, {"ManualPower", "true"}}; // пока нет команд питания
        // Паузы между нажатиями — как у устройств из базы Logitech.
        device.timing = {{"PressPreSilence", "500"}, {"PressInterKey", "100"},
                         {"HoldPreSilence", "50"}, {"HoldInterKey", "100"}};
        updated.devices.push_back(std::move(device));

        // В существующих активностях новое устройство не участвует.
        for (auto& activity : updated.activities) {
            activity.powerOff.push_back(id);
        }
        return {};
    });
    if (!added) {
        return std::unexpected(std::move(added.error()));
    }
    return id;
}

Result<void> ConfigDocument::learnCommand(const std::string& deviceId, const std::string& name,
                                          const ir::IrSignal& signal) {
    if (auto editable = checkIrEditing(); !editable) {
        return editable;
    }
    if (name.empty()) {
        return makeError(ErrorCode::Format, "the command must have a name");
    }
    if (signal.durations.empty()) {
        return makeError(ErrorCode::Format, "the signal is empty — the remote received nothing");
    }
    if (impl_->model.findDevice(deviceId) == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    const formats::Bytes entry = ir::encodeRawEntry(signal);
    return detail::mutateModelWithIr(*impl_, [&](model::RemoteConfig& updated, detail::IrData& ir) -> Result<void> {
        const auto index = detail::internRawCode(ir, entry);
        if (!index) {
            return std::unexpected(std::move(index.error()));
        }

        model::Device* device = updated.findDevice(deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        // Заново выученная — прежний сигнал заменяется.
        model::Command& command = upsertCommand(*device, name);
        command.protocol = -1;
        command.code = detail::rawCode(*index);

        if (name == "PowerOn" || name == "PowerOff" || name == "PowerToggle") {
            describePower(updated, *device, deviceId);
        }
        return {};
    });
}

Result<bool> ConfigDocument::setProtocolCommand(const std::string& deviceId, const std::string& name,
                                                const std::string& protocol, std::uint32_t address,
                                                std::uint32_t command) {
    if (auto editable = checkIrEditing(); !editable) {
        return std::unexpected(std::move(editable.error()));
    }
    if (name.empty()) {
        return makeError(ErrorCode::Format, "the command must have a name");
    }
    if (impl_->model.findDevice(deviceId) == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    // Сигнал нужен в любом случае: он проверяет диапазоны и пригодится, если протоколом не выйдет.
    auto signal = ir::encode(protocol, address, command);
    if (!signal) {
        return std::unexpected(std::move(signal.error()));
    }
    // Таблица протоколов не читается или полна, пульт протокол так не хранит или проверка
    // исполнением не прошла — сигналом.
    if (auto native = ir::nativeCommand(protocol, address, command);
        native && storeNative(*impl_, deviceId, name, *native)) {
        return true;
    }
    if (auto learned = learnCommand(deviceId, name, *signal); !learned) {
        return std::unexpected(std::move(learned.error()));
    }
    return false;
}

Result<bool> ConfigDocument::storeLearned(const std::string& deviceId, const std::string& name,
                                          const ir::IrSignal& signal) {
    if (auto editable = checkIrEditing(); !editable) {
        return std::unexpected(std::move(editable.error()));
    }
    if (name.empty()) {
        return makeError(ErrorCode::Format, "the command must have a name");
    }
    if (impl_->model.findDevice(deviceId) == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    if (const auto decoded = ir::nativeProtocolOf(signal)) {
        if (auto native = ir::nativeCommand(decoded->protocol, decoded->address, decoded->command);
            native && storeNative(*impl_, deviceId, name, *native)) {
            return true;
        }
    }
    // Сохраняется сам выученный сигнал, а не собранный заново: у него родная несущая.
    if (auto learned = learnCommand(deviceId, name, signal); !learned) {
        return std::unexpected(std::move(learned.error()));
    }
    return false;
}

std::string ConfigDocument::CommandUse::text() const {
    switch (place) {
    case Place::DeviceButtons: return "device buttons";
    case Place::ActivityButtons: return "buttons of activity “" + name + "”";
    case Place::DeviceStates: return "power or inputs of the device";
    case Place::ActivityStart: return "start of activity “" + name + "”";
    case Place::MacroButton: return "macro button " + name;
    }
    return {};
}

std::vector<ConfigDocument::CommandUse> ConfigDocument::commandUsage(const std::string& deviceId,
                                                                     const std::string& name) const {
    std::vector<CommandUse> places;
    const std::string action = deviceId + "_" + name + "_";
    auto usesIn = [&](const std::vector<model::ControlGroup>& groups) {
        for (const auto& group : groups) {
            for (const auto& button : group.buttons) {
                // После модификатора «_» нет: «Input» не должна находить кнопки «Input_HDMI1».
                if (button.actionId.starts_with(action) && button.actionId.find('_', action.size()) == std::string::npos) {
                    return true;
                }
            }
        }
        return false;
    };
    const model::Device* device = impl_->model.findDevice(deviceId);
    if (device != nullptr && usesIn(device->controlGroups)) {
        places.push_back({CommandUse::Place::DeviceButtons, {}});
    }
    for (const auto& activity : impl_->model.activities) {
        if (usesIn(activity.controlGroups)) {
            places.push_back({CommandUse::Place::ActivityButtons, activity.label});
        }
    }

    // Действия «отправить команду» — в описании питания и входов и при запуске активностей.
    auto sendsModel = [&](const std::vector<model::ActionStep>& steps) {
        for (const auto& step : steps) {
            if (modelParameter(step, "DeviceId") == deviceId && modelParameter(step, "Command") == name) {
                return true;
            }
        }
        return false;
    };
    if (device != nullptr) {
        bool found = false;
        for (const auto& state : device->states) {
            for (const auto& group : state.groups) {
                for (const auto& stateAction : group.actions) {
                    if (sendsModel(stateAction.steps)) {
                        found = true;
                        break;
                    }
                }
            }
        }
        if (found) {
            places.push_back({CommandUse::Place::DeviceStates, {}});
        }
    }
    for (const auto& activity : impl_->model.activities) {
        if (sendsModel(activity.steps)) {
            places.push_back({CommandUse::Place::ActivityStart, activity.label});
        }
    }
    // Макросы — шаги в ActionLists.xml: определения действий этого формата живут в файле (D2.2).
    for (const std::string& listName :
         detail::macroNamesUsingCommand(impl_->actionLists, deviceId, name)) {
        places.push_back({CommandUse::Place::MacroButton, listName});
    }
    return places;
}

Result<void> ConfigDocument::removeCommand(const std::string& deviceId, const std::string& name) {
    if (const auto usage = commandUsage(deviceId, name); !usage.empty()) {
        std::string list;
        for (const auto& place : usage) {
            list += (list.empty() ? "" : ", ") + place.text();
        }
        return makeError(ErrorCode::Unsupported, "the command is used: %1", {list});
    }
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Device* device = updated.findDevice(deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        auto found = std::ranges::find_if(device->commands,
                                          [&](const model::Command& command) { return command.name == name; });
        if (found == device->commands.end()) {
            return makeError(ErrorCode::NotFound, "no command “%1”", {name});
        }
        device->commands.erase(found);
        return {};
    });
}

Result<void> ConfigDocument::setCommandDisabled(const std::string& deviceId, const std::string& name,
                                                std::string_view targetModel, bool disabled) {
    if (targetModel.empty() ||
        (catalogModel(targetModel) == nullptr && remoteProfile(targetModel) == nullptr)) {
        return makeError(ErrorCode::Unsupported, "unknown target remote: %1", {std::string(targetModel)});
    }
    const std::string model(targetModel);
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Device* device = updated.findDevice(deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        auto found = std::ranges::find_if(device->commands,
                                          [&](const model::Command& command) { return command.name == name; });
        if (found == device->commands.end()) {
            return makeError(ErrorCode::NotFound, "no command “%1”", {name});
        }
        if (disabled) {
            if (std::ranges::find(found->disabledFor, model) == found->disabledFor.end()) {
                found->disabledFor.push_back(model);
            }
        } else {
            std::erase(found->disabledFor, model);
        }
        return {};
    });
}

Result<void> ConfigDocument::clearCommandUses(const std::string& deviceId, const std::string& name) {
    const model::Device* device = impl_->model.findDevice(deviceId);
    if (device == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
    }
    if (device->findCommand(name) == nullptr) {
        return makeError(ErrorCode::NotFound, "no command “%1”", {name});
    }
    // ActionId: <устройство>_<команда>_<модификатор>; после модификатора «_» нет — так команда
    // «Input» не захватит кнопки команды «Input_HDMI1».
    const std::string prefix = deviceId + "_" + name + "_";
    auto sendsCommand = [&prefix](const model::Button& button) {
        return button.actionId.starts_with(prefix) && button.actionId.find('_', prefix.size()) == std::string::npos;
    };
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Device* target = updated.findDevice(deviceId);
        if (target == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        auto clearButtons = [&](std::vector<model::ControlGroup>& groups) {
            for (auto& group : groups) {
                std::erase_if(group.buttons, sendsCommand);
            }
            // Пустая группа кнопок не остаётся — то же решение, что в Check и Buttons.
            std::erase_if(groups, [](const model::ControlGroup& group) { return group.buttons.empty(); });
        };
        clearButtons(target->controlGroups);
        for (auto& activity : updated.activities) {
            clearButtons(activity.controlGroups);
            std::erase_if(activity.steps, [&](const model::ActionStep& step) {
                return modelParameter(step, "DeviceId") == deviceId && modelParameter(step, "Command") == name;
            });
        }
        return {};
    });
}

std::optional<ir::IrSignal> ConfigDocument::commandSignal(const std::string& deviceId, const std::string& name) const {
    auto details = commandDetails(deviceId, name);
    return details ? std::optional(std::move(details->signal)) : std::nullopt;
}

std::string ConfigDocument::CommandDetails::rawData() const {
    if (decoded) {
        return decoded->rawData();
    }
    return ir::bitsToHex(codeBits);
}

Result<std::size_t> ConfigDocument::recoverIrTables(const ConfigDocument& source) {
    if (irStorage() == IrStorage::DeviceSequence) {
        return detail::sequenceEditError();
    }
    detail::IrData candidate = *impl_->ir;
    std::size_t recovered = 0;
    for (const bool raw : {false, true}) {
        auto& target = raw ? candidate.ssIr : candidate.irProto;
        if (target.table) continue;
        const auto& donor = raw ? source.impl_->ir->ssIr : source.impl_->ir->irProto;
        const bool needed = std::ranges::any_of(impl_->model.devices, [raw](const auto& device) {
            return std::ranges::any_of(device.commands, [raw](const auto& command) {
                return (command.protocol == -1) == raw;
            });
        });
        if (!needed) continue;
        if (!donor.table) {
            return makeError(ErrorCode::Format, "the backup has no readable %1", {raw ? "SsIr.bin" : "IrProto.bin"});
        }
        if (!raw) {
            const auto hash = impl_->model.protocolsHash.value_or("");
            auto donorFile = formats::buildIrProto(*donor.table);
            if (!donorFile) {
                return wrapError(donorFile.error(), "the backup protocol table cannot be used");
            }
            if (hash.empty() || hash != formats::protocolHash(*donorFile)) {
                return makeError(ErrorCode::Format, "the backup protocol table has a different hash");
            }
        }
        for (const auto& device : impl_->model.devices) {
            const auto* otherDevice = source.impl_->model.findDevice(device.id);
            for (const auto& command : device.commands) {
                if ((command.protocol == -1) != raw) continue;
                const auto* other = otherDevice ? otherDevice->findCommand(command.name) : nullptr;
                if (!other || other->protocol != command.protocol || other->code != command.code) {
                    return makeError(ErrorCode::Format, "the backup has a different reference for command %1", {command.name});
                }
                const auto details = source.commandDetails(device.id, command.name);
                if (!details || details->signal.durations.empty()) {
                    return makeError(ErrorCode::Format, "the backup cannot render command %1", {command.name});
                }
            }
        }
        target = donor;
        ++recovered;
    }
    impl_->ir = std::make_shared<const detail::IrData>(std::move(candidate));
    return recovered;
}

Result<ConfigDocument::CommandDetails> ConfigDocument::commandDetails(const std::string& deviceId,
                                                                      const std::string& name) const {
    const model::Device* device = impl_->model.findDevice(deviceId);
    const model::Command* command = device != nullptr ? device->findCommand(name) : nullptr;
    if (command == nullptr) {
        return makeError(ErrorCode::NotFound, "no command “%1”", {name});
    }
    CommandDetails details;
    if (irStorage() == IrStorage::DeviceSequence) {
        // Device Sequence: сигнал — записанная последовательность SsIr.bin, а не протокол.
        if (!command->press) {
            return makeError(ErrorCode::Format,
                             "command “%1” has no press sequence: Device Sequence commands need <Press> in <Data>",
                             {name});
        }
        const auto press = resolveSequence(impl_->ir->sequences, *command->press, name, false);
        if (!press) {
            return std::unexpected(std::move(press.error()));
        }
        const auto signal = formats::firstFrameSignal(**press);
        if (!signal) {
            return makeError(ErrorCode::Format, "the press sequence of command “%1” has no IR frame", {name});
        }
        details.signal = *signal;
        details.learned = true;
        details.deviceSequence = true;
        if (command->hold) {
            const auto hold = resolveSequence(impl_->ir->sequences, *command->hold, name, true);
            if (!hold) {
                return std::unexpected(std::move(hold.error()));
            }
            const auto holdSignal = formats::firstFrameSignal(**hold);
            if (!holdSignal) {
                return makeError(ErrorCode::Format, "the hold sequence of command “%1” has no IR frame", {name});
            }
            details.holdSignal = *holdSignal;
        }
        details.decoded = ir::decode(details.signal);
        return details;
    }
    if (backend()->format() == ConfigFormat::BinaryHid && command->code.empty() && !command->native.empty()) {
        const auto raw = nlohmann::json::parse(command->native, nullptr, false);
        if (!raw.is_object() || !raw.contains("format") || raw["format"] != "HarmonyBinaryIR" ||
            !raw.contains("durations") || !raw["durations"].is_array())
            return makeError(ErrorCode::Format, "the imported HID command has no readable waveform");
        try {
            details.signal.frequency = static_cast<std::uint32_t>(raw.value("frequency", 0.0));
            details.signal.durations = raw.at("durations").get<std::vector<int>>();
        } catch (const nlohmann::json::exception&) {
            return makeError(ErrorCode::Format, "the imported HID command waveform is invalid");
        }
        if (details.signal.durations.empty())
            return makeError(ErrorCode::Unsupported, "the waveform of this native HID command has not been decoded");
        details.decoded = ir::decode(details.signal);
        return details;
    }
    if (command->protocol == -1) {
        // Выученная: <Code>0xFFFF{номер}00</Code>, сигнал — в SsIr.bin.
        const auto& rawFile = impl_->ir->ssIr;
        if (!rawFile.present) {
            return makeError(ErrorCode::Format, "SsIr.bin is missing: restore the signal table from the original remote backup");
        }
        if (rawFile.error) return std::unexpected(*rawFile.error);
        const auto& table = rawFile.table;
        const auto index = detail::rawIndex(command->code);
        if (!table || !index || *index >= table->entries.size()) {
            return makeError(ErrorCode::Format, "the learned command's signal is not in SsIr.bin");
        }
        auto signal = ir::decodeRawEntry(table->entries[*index]);
        if (!signal) {
            return std::unexpected(std::move(signal.error()));
        }
        details.learned = true;
        details.signal = std::move(*signal);
    } else {
        // По протоколу: биты из <Code>, тайминги — из записи IrProto.bin.
        const auto& protocolFile = impl_->ir->irProto;
        if (!protocolFile.present) {
            return makeError(ErrorCode::Format, "IrProto.bin is missing: this command requires the protocol table from the original remote backup");
        }
        if (protocolFile.error) {
            return std::unexpected(*protocolFile.error);
        }
        const auto& table = protocolFile.table;
        const auto index = static_cast<std::size_t>(command->protocol);
        if (!table || index >= table->entries.size()) {
            return makeError(ErrorCode::Format, "protocol %1 is not in IrProto.bin", {std::to_string(command->protocol)});
        }
        const formats::Bytes& entry = table->entries[index];
        auto code = ir::parseProtocolCode(command->code);
        Result<ir::IrSignal> signal = !code ? Result<ir::IrSignal>(std::unexpected(code.error()))
                                      : simpleLayout(entry) ? ir::renderProtocol(entry, *code)
                                                            : Result<ir::IrSignal>(ir::IrSignal{});
        if (code) {
            details.codeBits = code->bits();
        }
        // Простой разбор понимает не все коды (этап нажатия пуст, как у RC5 и RC6; заголовок
        // отдельным элементом, как у JVC). Тогда — исполнение, как на пульте.
        if (!signal || signal->durations.empty()) {
            auto bytes = ir::codeBytes(command->code);
            auto run = bytes ? ir::runCarrier(entry, *bytes) : std::unexpected(bytes.error());
            if (run && !run->signal.durations.empty()) {
                signal = std::move(run->signal);
            } else if (!signal) {
                return std::unexpected(std::move(run ? signal.error() : run.error()));
            }
        }
        details.signal = std::move(*signal);
    }
    details.decoded = ir::decode(details.signal);
    return details;
}

Result<formats::SsirSequence> ConfigDocument::commandSequence(const std::string& deviceId,
                                                               const std::string& name, bool hold) const {
    const model::Device* device = impl_->model.findDevice(deviceId);
    const model::Command* command = device != nullptr ? device->findCommand(name) : nullptr;
    if (command == nullptr) {
        return makeError(ErrorCode::NotFound, "no command “%1”", {name});
    }
    if (hold) {
        if (!command->hold) {
            return makeError(ErrorCode::Format, "command “%1” has no hold sequence", {name});
        }
    } else if (!command->press) {
        return makeError(ErrorCode::Format, "command “%1” has no press sequence", {name});
    }
    const auto found = resolveSequence(impl_->ir->sequences, hold ? *command->hold : *command->press, name, hold);
    if (!found) {
        return std::unexpected(std::move(found.error()));
    }
    return **found;
}

namespace {

/// Короткое описание сигнала для таблицы сравнения.
std::string describeSignal(const Result<ConfigDocument::CommandDetails>& details) {
    if (!details) {
        return "?";
    }
    if (details->decoded) {
        return details->decoded->text();
    }
    return details->learned ? "learned" : "?";
}

/// Сравнение строк без учёта регистра (для порядка в таблице).
bool lessNoCase(const std::string& a, const std::string& b) {
    return std::ranges::lexicographical_compare(a, b, [](unsigned char x, unsigned char y) {
        return std::tolower(x) < std::tolower(y);
    });
}

/// Экранные привязки команды в порядке позиций. Макросы имеют другой ActionId.
std::vector<CommandScreenButton> commandScreenButtons(const model::Device& device, const std::string& command) {
    const std::string prefix = device.id + "_" + command + "_";
    std::vector<CommandScreenButton> buttons;
    for (const auto& group : device.controlGroups) {
        for (const auto& button : group.buttons) {
            const std::string_view action = button.actionId;
            if (!button.name.empty() || button.position < 0 || !action.starts_with(prefix)) {
                continue;
            }
            const auto modifier = action.substr(prefix.size());
            if (modifier == "Hold" || modifier == "Press") {
                buttons.push_back({button.label, button.icon, std::string(modifier), button.position});
            }
        }
    }
    std::ranges::stable_sort(buttons, {}, &CommandScreenButton::position);
    return buttons;
}

/// Кнопки без аналога на другом экране. Аналог может быть на другой позиции.
std::vector<CommandScreenButton> missingButtons(const std::vector<CommandScreenButton>& source,
                                                std::vector<CommandScreenButton> target) {
    std::vector<CommandScreenButton> missing;
    for (const auto& button : source) {
        const auto match = std::ranges::find_if(target, [&](const CommandScreenButton& other) {
            return button.label == other.label && button.icon == other.icon && button.modifier == other.modifier;
        });
        if (match == target.end()) {
            missing.push_back(button);
        } else {
            target.erase(match);
        }
    }
    return missing;
}

} // namespace

std::vector<CommandComparison> ConfigDocument::compareDeviceCommands(const std::string& firstId,
                                                                     const std::string& secondId) const {
    const model::Device* first = impl_->model.findDevice(firstId);
    const model::Device* second = impl_->model.findDevice(secondId);
    if (first == nullptr || second == nullptr) {
        return {};
    }
    std::vector<CommandComparison> result;
    for (const auto& command : first->commands) {
        CommandComparison item;
        item.name = command.name;
        const auto mine = commandDetails(firstId, command.name);
        item.first = describeSignal(mine);
        const model::Command* other = second->findCommand(command.name);
        if (other == nullptr) {
            item.status = CommandComparison::Status::OnlyFirst;
        } else {
            const auto theirs = commandDetails(secondId, command.name);
            item.second = describeSignal(theirs);
            bool same = other->protocol == command.protocol && other->code == command.code;
            if (!same && mine && theirs) {
                same = ir::sameSignal(mine->signal, theirs->signal);
            }
            item.status = same ? CommandComparison::Status::Same : CommandComparison::Status::Different;
        }
        result.push_back(std::move(item));
    }
    for (const auto& command : second->commands) {
        if (first->findCommand(command.name) == nullptr) {
            CommandComparison item;
            item.name = command.name;
            item.status = CommandComparison::Status::OnlySecond;
            item.second = describeSignal(commandDetails(secondId, command.name));
            result.push_back(std::move(item));
        }
    }
    for (auto& item : result) {
        if (item.status != CommandComparison::Status::OnlySecond) {
            item.firstButtons = commandScreenButtons(*first, item.name);
        }
        if (item.status != CommandComparison::Status::OnlyFirst) {
            item.secondButtons = commandScreenButtons(*second, item.name);
        }
        item.missingOnFirst = !missingButtons(item.secondButtons, item.firstButtons).empty();
        item.missingOnSecond = !missingButtons(item.firstButtons, item.secondButtons).empty();
    }
    std::ranges::stable_sort(result, lessNoCase, &CommandComparison::name);
    return result;
}

Result<int> ConfigDocument::copyCommands(const std::string& fromId, const std::string& toId,
                                         const std::vector<std::string>& names,
                                         const std::vector<std::string>& screenCommands) {
    if (irStorage() == IrStorage::DeviceSequence) {
        return detail::sequenceEditError();
    }
    const model::Device* from = impl_->model.findDevice(fromId);
    if (from == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {fromId});
    }
    const model::Device* to = impl_->model.findDevice(toId);
    if (to == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1", {toId});
    }
    if (fromId == toId) {
        return makeError(ErrorCode::Format, "commands cannot be copied to the same device");
    }
    for (const auto& name : names) {
        if (from->findCommand(name) == nullptr) {
            return makeError(ErrorCode::NotFound, "no command “%1”", {name});
        }
    }
    std::vector<std::pair<CommandScreenButton, std::string>> buttons;
    const std::set<std::string> commandsWithButtons(screenCommands.begin(), screenCommands.end());
    for (const auto& name : commandsWithButtons) {
        if (from->findCommand(name) == nullptr ||
            (to->findCommand(name) == nullptr && std::ranges::find(names, name) == names.end())) {
            return makeError(ErrorCode::NotFound, "no command “%1”", {name});
        }
        for (auto& button : missingButtons(commandScreenButtons(*from, name), commandScreenButtons(*to, name))) {
            buttons.emplace_back(std::move(button), name);
        }
    }
    std::ranges::stable_sort(buttons, {}, [](const auto& entry) { return entry.first.position; });
    std::set<int> taken;
    if (!buttons.empty()) {
        for (const auto& group : to->controlGroups) {
            for (const auto& button : group.buttons) {
                if (button.name.empty()) {
                    taken.insert(button.position);
                }
            }
        }
    }
    int copied = 0;
    auto changed = detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Device* source = updated.findDevice(fromId);
        model::Device* target = updated.findDevice(toId);
        if (source == nullptr || target == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {fromId});
        }
        bool power = false;
        for (const auto& name : names) {
            const model::Command* src = source->findCommand(name);
            if (src == nullptr) {
                return makeError(ErrorCode::NotFound, "no command “%1”", {name});
            }
            model::Command& copy = upsertCommand(*target, name);
            copy.fromDatabase = src->fromDatabase; // код по-прежнему подобран из базы
            copy.protocol = src->protocol;
            copy.code = src->code;
            ++copied;
            power = power || name == "PowerOn" || name == "PowerOff" || name == "PowerToggle";
        }
        if (power) {
            describePower(updated, *target, toId);
        }
        for (const auto& [button, command] : buttons) {
            int place = button.position;
            if (taken.contains(place)) {
                place = 0;
                while (taken.contains(place)) {
                    ++place;
                }
            }
            taken.insert(place);
            model::Button created;
            created.label = button.label;
            created.icon = button.icon;
            created.position = place;
            created.actionId = toId + "_" + command + "_" + button.modifier;
            softGroup(target->controlGroups).buttons.push_back(std::move(created));
        }
        return {};
    });
    if (!changed) {
        return std::unexpected(std::move(changed.error()));
    }
    return copied;
}

// --- Общие помощники устройств (объявлены в configDocumentImpl.h) ---------------------

namespace detail {

std::unexpected<Error> sequenceEditError() {
    return makeError(ErrorCode::Unsupported,
                     "this configuration stores IR as Device Sequences: changing the IR data is not supported yet");
}

std::string uniqueId(const model::RemoteConfig& config) {
    static std::mt19937 generator{std::random_device{}()};
    std::uniform_int_distribution<int> digits(10'000'000, 99'999'999);
    for (;;) {
        std::string id = std::to_string(digits(generator));
        if (config.findDevice(id) == nullptr && config.findActivity(id) == nullptr) {
            return id;
        }
    }
}

std::string uniqueLabel(const model::RemoteConfig& config, const std::string& label) {
    auto taken = [&](const std::string& candidate) {
        return std::ranges::any_of(config.devices,
                                   [&](const model::Device& device) { return device.displayName() == candidate; });
    };
    if (!taken(label)) {
        return label;
    }
    for (int n = 2;; ++n) {
        std::string candidate = label + " (" + std::to_string(n) + ")";
        if (!taken(candidate)) {
            return candidate;
        }
    }
}

std::string rawCode(std::size_t index) {
    char text[16];
    std::snprintf(text, sizeof text, "0xFFFF%02X%02X", static_cast<unsigned>(index & 0xFF),
                  static_cast<unsigned>((index >> 8) & 0xFF));
    return text;
}

std::optional<std::size_t> rawIndex(std::string_view code) {
    if (code.size() < 10 || !(code.starts_with("0xFFFF") || code.starts_with("0xffff"))) {
        return std::nullopt;
    }
    unsigned low = 0;
    unsigned high = 0;
    if (std::from_chars(code.data() + 6, code.data() + 8, low, 16).ec != std::errc{} ||
        std::from_chars(code.data() + 8, code.data() + 10, high, 16).ec != std::errc{}) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(low | (high << 8));
}

} // namespace detail

} // namespace harmony
