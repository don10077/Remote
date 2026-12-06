/**
 * @file configDocumentAdd.cpp
 * @brief Добавление в конфигурацию: перенос устройства из другой конфигурации и новая активность.
 *
 * Модель — главное содержимое (P3): перенос собирает копию устройства из модели источника,
 * активность строится на модели; текст XML собирается писателем.
 *
 * Хеш протоколов хранится в модели один раз (`protocolsHash`); писатель восстанавливает
 * из него и свойство ProtocolCacheHash, и <Protocols><Hash>.
 */

#include "configDocumentImpl.h"

#include "activityTemplate.h"
#include "harmony/core/activityDraft.h"
#include "harmony/core/remoteFamily.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>

namespace harmony {

namespace {

/// Таблица, в которую можно добавлять записи; создаёт пустую, если файла не было.
Result<formats::IrTable*> writableTable(detail::TableFile& file, std::string_view fileName) {
    if (!file.present) {
        file.present = true;
        file.table = formats::IrTable{};
    }
    if (!file.table) {
        return wrapError(ErrorCode::Format, *file.error, "%1 of this configuration is not readable",
                         {std::string(fileName)});
    }
    return &*file.table;
}

} // namespace

Result<std::size_t> detail::internProtocol(IrData& ir, const formats::Bytes& entry) {
    auto table = writableTable(ir.irProto, formats::kIrProtoFileName);
    if (!table) {
        return std::unexpected(std::move(table.error()));
    }
    const std::size_t index = (*table)->intern(entry);
    if (index > kMaxProtocolIndex || !formats::fitsOffsets(**table)) {
        return makeError(ErrorCode::Format, "no room for a new protocol in IrProto.bin");
    }
    return index;
}

Result<std::size_t> detail::internRawCode(IrData& ir, const formats::Bytes& entry) {
    auto table = writableTable(ir.ssIr, formats::kSsIrFileName);
    if (!table) {
        return std::unexpected(std::move(table.error()));
    }
    const std::size_t index = (*table)->intern(entry);
    if (index > kMaxRawIndex || !formats::fitsOffsets(**table)) {
        return makeError(ErrorCode::Format, "no room for a new code in SsIr.bin");
    }
    return index;
}

std::optional<detail::InternedProtocol> detail::tryInternProtocol(IrData& ir, const formats::Bytes& entry) {
    auto writable = writableTable(ir.irProto, formats::kIrProtoFileName);
    if (!writable) {
        return std::nullopt;
    }
    formats::IrTable& table = **writable;
    const std::size_t before = table.entries.size();
    const std::size_t index = table.intern(entry);
    if (index <= kMaxProtocolIndex && formats::fitsOffsets(table)) {
        return InternedProtocol{.index = index, .added = table.entries.size() != before};
    }
    if (table.entries.size() != before) {
        table.entries.pop_back(); // не поместилась — не оставлять
    }
    return std::nullopt;
}

namespace {

using detail::modelParameter;
using detail::setValueStep;
using detail::syncActivityInputs;
using detail::updateModelProtocolHash;

constexpr const char* kHardGroup = "HardButtons";

/**
 * @brief Заменяет id устройства в его модели: сам id, DeviceId шагов, префиксы ActionId.
 *
 * Прежний код обходил всё дерево устройства; в модели ссылками на id будут поля:
 * кнопки (ActionId), шаги состояний и цифровой клавиатуры (Parameter DeviceId).
 */
void renameDeviceId(model::Device& device, const std::string& from, const std::string& to) {
    device.id = to;
    auto renameStep = [&](model::ActionStep& step) {
        for (auto& [name, value] : step.parameters) {
            if (name == "DeviceId" && value == from) {
                value = to;
            }
        }
    };
    for (auto& group : device.controlGroups) {
        for (auto& button : group.buttons) {
            if (button.actionId.starts_with(from + "_")) {
                button.actionId = to + button.actionId.substr(from.size());
            }
        }
    }
    for (auto& state : device.states) {
        for (auto& group : state.groups) {
            for (auto& action : group.actions) {
                for (auto& step : action.steps) {
                    renameStep(step);
                }
            }
        }
    }
    if (device.numeric) {
        for (auto& [section, key] : device.numeric->keys) {
            renameStep(key.step);
        }
    }
}

/// Число из 16 бит little endian, записанное в коде команды с позиции @p byte («0x» не считая).
std::optional<unsigned> codeWord(const std::string& code, std::size_t byte) {
    const std::size_t at = 2 + byte * 2;
    if (!code.starts_with("0x") || code.size() < at + 4) {
        return std::nullopt;
    }
    unsigned low = 0;
    unsigned high = 0;
    const char* text = code.data() + at;
    if (std::from_chars(text, text + 2, low, 16).ec != std::errc{} ||
        std::from_chars(text + 2, text + 4, high, 16).ec != std::errc{}) {
        return std::nullopt;
    }
    return low | (high << 8);
}

/// Записывает 16-битное число в код команды, сохраняя регистр шестнадцатеричных цифр.
void setCodeWord(std::string& code, std::size_t byte, unsigned value) {
    const bool lower = std::ranges::any_of(code.substr(2), [](char c) {
        return std::islower(static_cast<unsigned char>(c)) != 0;
    });
    char text[5];
    std::snprintf(text, sizeof text, lower ? "%02x%02x" : "%02X%02X", value & 0xFFU, (value >> 8) & 0xFFU);
    code.replace(2 + byte * 2, 4, text);
}

/// Запись таблицы источника по номеру.
Result<const formats::Bytes*> sourceEntry(const detail::TableFile& file, std::string_view fileName,
                                          std::size_t index) {
    const std::string name(fileName);
    if (!file.present) {
        return makeError(ErrorCode::Format, "the source configuration has no file %1", {name});
    }
    if (!file.table) {
        return wrapError(ErrorCode::Format, *file.error, "%1 of the source is not readable", {name});
    }
    if (index >= file.table->entries.size()) {
        return makeError(ErrorCode::Format, "%1 of the source: no entry %2", {name, std::to_string(index)});
    }
    return &file.table->entries[index];
}

/**
 * @brief Переносит ИК-данные команд устройства в таблицы документа и перенумеровывает ссылки.
 *
 * Номер протокола стоит и в @c protocol, и в первых двух байтах кода; у сырого кода
 * (protocol -1) номер записи SsIr.bin — во вторых двух байтах.
 */
Result<void> remapCommands(model::Device& device, const detail::IrData& source, detail::IrData& target) {
    for (auto& command : device.commands) {
        // Причина — отдельный текст (переводится в интерфейсе), уточнение — имя команды.
        auto fail = [&](const char* why) {
            return wrapError(ErrorCode::Format, Error(ErrorCode::Format, why), "command “%1”", {command.name});
        };

        if (command.protocol >= 0) {
            if (codeWord(command.code, 0) != static_cast<unsigned>(command.protocol)) {
                return fail("the code does not start with the protocol number");
            }
            auto entry = sourceEntry(source.irProto, formats::kIrProtoFileName,
                                     static_cast<std::size_t>(command.protocol));
            if (!entry) {
                return std::unexpected(std::move(entry.error()));
            }
            const auto index = detail::internProtocol(target, **entry);
            if (!index) {
                return std::unexpected(std::move(index.error()));
            }
            command.protocol = static_cast<int>(*index);
            setCodeWord(command.code, 0, static_cast<unsigned>(*index));
        } else if (command.protocol == -1) {
            const auto rawIndex = codeWord(command.code, 2);
            if (codeWord(command.code, 0) != 0xFFFFU || !rawIndex) {
                return fail("unknown raw code reference format");
            }
            auto entry = sourceEntry(source.ssIr, formats::kSsIrFileName, *rawIndex);
            if (!entry) {
                return std::unexpected(std::move(entry.error()));
            }
            const auto index = detail::internRawCode(target, **entry);
            if (!index) {
                return std::unexpected(std::move(index.error()));
            }
            setCodeWord(command.code, 2, static_cast<unsigned>(*index));
        } else {
            return fail("invalid protocol number");
        }
    }
    return {};
}

template <typename T>
bool contains(const std::vector<T>& list, const T& value) {
    return std::ranges::find(list, value) != list.end();
}

/// Свойства активности по её типу (заменяют прежние).
void fillProperties(model::Activity& activity, const std::string& type) {
    activity.properties.clear();
    for (const auto& [name, value] : detail::activityProperties(type)) {
        activity.properties.emplace_back(name, value);
    }
}

/// Группа аппаратных кнопок по плану назначения.
void fillHardButtons(model::Activity& activity, const std::vector<HardButtonAssignment>& plan) {
    if (plan.empty()) {
        return;
    }
    model::ControlGroup group;
    group.name = kHardGroup;
    for (const auto& button : plan) {
        model::Button created;
        created.name = button.key;
        created.actionId = button.deviceId + "_" + button.command + "_Hold";
        group.buttons.push_back(std::move(created));
    }
    activity.controlGroups.push_back(std::move(group));
}

/**
 * @brief Роли — заново, в порядке пульта: управление, изображение, громкость.
 *
 * Громкость — устройство управления, если своё не указано; пустая роль не пишется.
 */
void fillRoles(model::Activity& activity, const ActivityDraft& draft) {
    activity.roles.clear();
    auto addRole = [&](const std::string& name, const std::string& deviceId) {
        if (deviceId.empty()) {
            return;
        }
        activity.roles.push_back({name, deviceId, true});
    };
    addRole("DEFAULT", draft.controlDevice);
    addRole("DISPLAY", draft.displayDevice);
    addRole("VOLUME", draft.volumeDevice.empty() ? draft.controlDevice : draft.volumeDevice);
}

/// Питание: включаются устройства черновика, остальные выключаются.
void fillPower(model::Activity& activity, const model::RemoteConfig& config, const ActivityDraft& draft) {
    activity.powerOn = draft.devices;
    activity.powerOff.clear();
    for (const auto& device : config.devices) {
        if (!contains(draft.devices, device.id)) {
            activity.powerOff.push_back(device.id);
        }
    }
}

/**
 * @brief Проверяет явные шаги запуска и переводит их в действия.
 *
 * Устройство должно быть в конфигурации, а команда — у этого устройства: шаг с опечаткой
 * пульт выполнить не сможет, поэтому такой черновик не сохраняется.
 */
Result<std::vector<model::ActionStep>> startStepsOf(const model::RemoteConfig& config,
                                                    const std::vector<MacroStep>& steps) {
    for (const MacroStep& item : steps) {
        const model::Device* device = config.findDevice(item.deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1 in a start step", {item.deviceId});
        }
        if (item.step.kind == StateStep::Kind::Command &&
            device->findCommand(item.step.command) == nullptr) {
            return makeError(ErrorCode::NotFound,
                             "the start step uses the command “%1”, which “%2” does not have",
                             {item.step.command, device->displayName()});
        }
    }
    return actionStepsOf(steps);
}

/**
 * @brief Проверяет черновик активности и дополняет его: управление по умолчанию — первое устройство.
 * @param config Конфигурация (устройства и их команды).
 * @param draft Черновик.
 * @param typesFromUserXml словарь имён типов — знание формата UserXml. false — словаря этого
 *        документа нет, и программа не может утверждать, что имени типа нет (U7).
 */
Result<ActivityDraft> checkDraft(const model::RemoteConfig& config, ActivityDraft draft,
                                 bool typesFromUserXml) {
    if (draft.label.empty()) {
        return makeError(ErrorCode::Format, "the activity must have a name");
    }
    if (draft.devices.empty()) {
        return makeError(ErrorCode::Format, "an activity must include at least one device");
    }
    if (typesFromUserXml && std::ranges::find(activityTypes(), draft.type) == activityTypes().end()) {
        return makeError(ErrorCode::Format, "unknown activity type “%1”", {draft.type});
    }
    for (const auto& id : draft.devices) {
        if (config.findDevice(id) == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {id});
        }
    }
    auto inDraft = [&](const std::string& id) { return std::ranges::find(draft.devices, id) != draft.devices.end(); };
    if (draft.controlDevice.empty()) {
        draft.controlDevice = draft.devices.front();
    }
    for (const std::string* role : {&draft.controlDevice, &draft.volumeDevice, &draft.displayDevice}) {
        if (!role->empty() && !inDraft(*role)) {
            return makeError(ErrorCode::Format, "the role's device is not turned on in the activity: %1", {*role});
        }
    }
    for (const auto& [deviceId, input] : draft.inputs) {
        const model::Device* device = config.findDevice(deviceId);
        if (device == nullptr || !inDraft(deviceId) ||
            std::ranges::find(device->inputs, input) == device->inputs.end()) {
            return makeError(ErrorCode::Format, "device %1 has no input “%2”", {deviceId, input});
        }
    }
    return draft;
}

/// Устройство, которому шлёт команда кнопки (начало ActionId до «_»).
std::string buttonDevice(const model::Button& button) {
    return button.actionId.substr(0, button.actionId.find('_'));
}

} // namespace

Result<void> ConfigDocument::checkIrData() const {
    if (irStorage() == IrStorage::DeviceSequence) {
        // Device Sequence: команды ссылаются на записанные последовательности; IrProto не нужен.
        const bool usesSequences = std::ranges::any_of(impl_->model.devices, [](const model::Device& device) {
            return std::ranges::any_of(device.commands, [](const model::Command& command) {
                return command.press.has_value() || command.hold.has_value();
            });
        });
        if (!usesSequences) {
            return {};
        }
        const detail::SequenceFile& file = impl_->ir->sequences;
        if (!file.present) {
            return makeError(ErrorCode::Format,
                             "file SsIr.bin is missing — Device Sequence commands cannot be copied without it");
        }
        if (!file.table) {
            return wrapError(ErrorCode::Format, *file.error, "file SsIr.bin could not be read");
        }
        return {};
    }

    bool usesProtocols = false;
    bool usesRawCodes = false;
    for (const auto& device : impl_->model.devices) {
        for (const auto& command : device.commands) {
            usesProtocols = usesProtocols || command.protocol >= 0;
            usesRawCodes = usesRawCodes || command.protocol == -1;
        }
    }
    auto check = [](bool used, const detail::TableFile& file, std::string_view fileName) -> Result<void> {
        const std::string name(fileName);
        if (!used) {
            return {};
        }
        if (!file.present) {
            return makeError(ErrorCode::Format, "file %1 is missing — IR commands cannot be copied without it", {name});
        }
        if (!file.table) {
            return wrapError(ErrorCode::Format, *file.error, "file %1 could not be read", {name});
        }
        return {};
    };
    if (auto protocols = check(usesProtocols, impl_->ir->irProto, formats::kIrProtoFileName); !protocols) {
        return protocols;
    }
    return check(usesRawCodes, impl_->ir->ssIr, formats::kSsIrFileName);
}

Result<std::string> ConfigDocument::importDevice(const ConfigDocument& source, const std::string& deviceId) {
    if (irStorage() == IrStorage::DeviceSequence || source.irStorage() == IrStorage::DeviceSequence) {
        return detail::sequenceEditError();
    }
    const Impl& from = *source.impl_;
    const model::Device* sourceDevice = from.model.findDevice(deviceId);
    if (sourceDevice == nullptr) {
        return makeError(ErrorCode::NotFound, "no device %1 in the source", {deviceId});
    }

    // Id и имя — до правки: они зависят от текущего состава конфигурации.
    const model::RemoteConfig& config = impl_->model;
    const bool idTaken = config.findDevice(deviceId) != nullptr || config.findActivity(deviceId) != nullptr;
    const std::string newId = idTaken ? detail::uniqueId(config) : deviceId;
    const std::string label = detail::uniqueLabel(config, sourceDevice->displayName());
    const bool needsPowerOff = sourceDevice->powerControlled;

    auto added = detail::mutateModelWithIr(*impl_, [&](model::RemoteConfig& updated, detail::IrData& ir) -> Result<void> {
        model::Device copy = *sourceDevice;
        if (newId != deviceId) {
            renameDeviceId(copy, deviceId, newId);
        }
        if (label != sourceDevice->displayName() || !sourceDevice->label.empty()) {
            copy.label = label;
        }
        if (auto remapped = remapCommands(copy, *from.ir, ir); !remapped) {
            return remapped;
        }
        updated.devices.push_back(std::move(copy));

        // Новое устройство не участвует в активностях: каждая его выключает.
        for (auto& activity : updated.activities) {
            activity.powerOff.push_back(newId);
            if (activity.isPowerOff() && needsPowerOff) {
                activity.steps.push_back(setValueStep(newId, "Power", "Off"));
            }
        }
        return updateModelProtocolHash(updated, ir.irProto);
    });
    if (!added) {
        return std::unexpected(std::move(added.error()));
    }
    return newId;
}

Result<std::string> ConfigDocument::addActivity(const ActivityDraft& request) {
    const model::RemoteConfig& config = impl_->model;
    auto checked = checkDraft(config, request, backend()->capabilities().deviceTypesFromUserXml);
    if (!checked) {
        return std::unexpected(std::move(checked.error()));
    }
    const ActivityDraft& draft = *checked;
    const std::string id = detail::uniqueId(config);
    const auto buttons = planHardButtons(config, draft);

    auto added = detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Activity activity;
        activity.id = id;
        activity.type = draft.type;
        activity.label = draft.label;
        fillProperties(activity, draft.type);
        activity.hasChannelList = draft.type == "VirtualTelevisionN"; // список каналов пульт ведёт сам
        fillHardButtons(activity, buttons);
        for (const auto& [deviceId, input] : draft.inputs) {
            activity.steps.push_back(setValueStep(deviceId, "Input", input));
        }
        if (draft.startSteps) {
            auto extra = startStepsOf(updated, *draft.startSteps);
            if (!extra) {
                return std::unexpected(std::move(extra.error()));
            }
            activity.steps.insert(activity.steps.end(), extra->begin(), extra->end());
        }
        fillRoles(activity, draft);
        fillPower(activity, updated, draft);
        syncActivityInputs(activity);
        updated.activities.push_back(std::move(activity));
        return {};
    });
    if (!added) {
        return std::unexpected(std::move(added.error()));
    }
    return id;
}

Result<void> ConfigDocument::updateActivity(const std::string& activityId, const ActivityDraft& request,
                                            bool reassignHardButtons) {
    const model::RemoteConfig& config = impl_->model;
    const model::Activity* current = config.findActivity(activityId);
    if (current == nullptr) {
        return makeError(ErrorCode::NotFound, "no activity %1", {activityId});
    }
    if (current->isPowerOff()) {
        return makeError(ErrorCode::Unsupported, "the remote itself defines the “turn everything off” setup");
    }
    auto checked = checkDraft(config, request, backend()->capabilities().deviceTypesFromUserXml);
    if (!checked) {
        return std::unexpected(std::move(checked.error()));
    }
    const ActivityDraft& draft = *checked;
    const auto plan = planHardButtons(config, draft);

    // Явные шаги запуска: шаги убранных устройств пропадают вместе с устройством.
    std::optional<std::vector<model::ActionStep>> explicitSteps;
    if (draft.startSteps) {
        std::vector<MacroStep> keptSteps;
        for (const auto& item : *draft.startSteps) {
            if (item.deviceId.empty() || contains(draft.devices, item.deviceId)) {
                keptSteps.push_back(item);
            }
        }
        auto checkedSteps = startStepsOf(config, keptSteps);
        if (!checkedSteps) {
            return std::unexpected(std::move(checkedSteps.error()));
        }
        explicitSteps = std::move(*checkedSteps);
    }

    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Activity* activity = nullptr;
        for (auto& item : updated.activities) {
            if (item.id == activityId) {
                activity = &item;
                break;
            }
        }
        if (activity == nullptr) {
            return makeError(ErrorCode::NotFound, "no activity %1", {activityId});
        }

        // Тип: свойства и список каналов — как у новой активности этого типа.
        if (draft.type != activity->type) {
            activity->type = draft.type;
            fillProperties(*activity, draft.type);
            activity->hasChannelList = draft.type == "VirtualTelevisionN";
        }
        activity->label = draft.label;

        // Кнопки убранных устройств не сработают — удаляем; аппаратные при желании назначаем заново.
        if (reassignHardButtons) {
            std::erase_if(activity->controlGroups,
                          [](const model::ControlGroup& group) { return group.name == kHardGroup; });
        }
        for (auto& group : activity->controlGroups) {
            std::erase_if(group.buttons, [&](const model::Button& button) {
                return !contains(draft.devices, buttonDevice(button));
            });
        }
        // Пустая группа кнопок не остаётся — то же решение, что в Check.
        std::erase_if(activity->controlGroups,
                      [](const model::ControlGroup& group) { return group.buttons.empty(); });
        if (reassignHardButtons) {
            fillHardButtons(*activity, plan);
        }

        // Действия при запуске: входы — по черновику и первыми; дальше явные шаги, если
        // пользователь их правил, иначе — прежние, кроме адресованных убранным устройствам.
        std::vector<model::ActionStep> kept;
        if (explicitSteps) {
            kept = *explicitSteps;
        } else {
            for (const auto& step : activity->steps) {
                const bool input = step.operation == "SetValue" && modelParameter(step, "State") == "Input";
                if (input) {
                    continue;
                }
                const std::string deviceId = modelParameter(step, "DeviceId");
                if (deviceId.empty() || contains(draft.devices, deviceId)) {
                    kept.push_back(step);
                }
            }
        }
        activity->steps.clear();
        for (const auto& [deviceId, input] : draft.inputs) {
            activity->steps.push_back(setValueStep(deviceId, "Input", input));
        }
        for (const auto& step : kept) {
            activity->steps.push_back(step);
        }

        // Роли и питание — заново.
        fillRoles(*activity, draft);
        fillPower(*activity, updated, draft);
        syncActivityInputs(*activity);
        return {};
    });
}

} // namespace harmony
