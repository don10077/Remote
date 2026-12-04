/**
 * @file configDocumentButtons.cpp
 * @brief Правка кнопок активности или устройства: аппаратные кнопки пульта и кнопки на экране.
 *
 * В модели владелец кнопок — устройство или активность, группы кнопок —
 * `ControlGroup` (экранные и аппаратные), кнопка — `Button`: имя клавиши или место на экране,
 * подпись, значок и действие «<устройство>_<команда>_<модификатор>».
 */

#include "configDocumentImpl.h"
#include "harmony/core/buttonIcons.h"

#include <algorithm>
#include <map>
#include <set>

namespace harmony {

namespace {

constexpr const char* kSoftGroup = "Misc";
constexpr const char* kHardGroup = "HardButtons";

/// Группы кнопок владельца в модели; пусто — владельца нет.
std::vector<model::ControlGroup>* ownerGroups(model::RemoteConfig& config, const ButtonOwner& owner) {
    if (owner.isDevice()) {
        model::Device* device = config.findDevice(owner.id);
        return device != nullptr ? &device->controlGroups : nullptr;
    }
    for (auto& activity : config.activities) {
        if (activity.id == owner.id) {
            return &activity.controlGroups;
        }
    }
    return nullptr;
}

/// Группа кнопок; @p create — создать, если нет (экранные — перед аппаратными).
model::ControlGroup* group(std::vector<model::ControlGroup>& groups, const std::string& name, bool create) {
    auto found = std::ranges::find(groups, name, &model::ControlGroup::name);
    if (found != groups.end()) {
        return &*found;
    }
    if (!create) {
        return nullptr;
    }
    auto hard = std::ranges::find(groups, kHardGroup, &model::ControlGroup::name);
    if (name == kSoftGroup && hard != groups.end()) {
        return &*groups.insert(hard, model::ControlGroup{name, {}});
    }
    return &*groups.insert(groups.end(), model::ControlGroup{name, {}});
}

/// Аппаратная кнопка в группе по имени; пусто — такой кнопки нет.
model::Button* hardButton(model::ControlGroup& controlGroup, const std::string& key) {
    auto found = std::ranges::find_if(controlGroup.buttons, [&key](const model::Button& button) {
        return button.name == key;
    });
    return found == controlGroup.buttons.end() ? nullptr : &*found;
}

/// Экранная кнопка по месту на экране; пусто — такой кнопки нет.
model::Button* softButton(model::ControlGroup& controlGroup, int position) {
    auto found = std::ranges::find_if(controlGroup.buttons, [position](const model::Button& button) {
        return button.position == position;
    });
    return found == controlGroup.buttons.end() ? nullptr : &*found;
}

/// Убирает группу, если в ней не осталось кнопок.
void dropIfEmpty(std::vector<model::ControlGroup>& groups, model::ControlGroup& controlGroup) {
    if (!controlGroup.buttons.empty()) {
        return;
    }
    auto found = std::ranges::find_if(groups, [&controlGroup](const model::ControlGroup& item) {
        return &item == &controlGroup;
    });
    if (found != groups.end()) {
        groups.erase(found);
    }
}

/// Команда из имени действия «<устройство>_<команда>_<модификатор>».
std::string commandOf(const std::string& actionId) {
    const auto first = actionId.find('_');
    const auto last = actionId.rfind('_');
    return first != std::string::npos && last > first ? actionId.substr(first + 1, last - first - 1)
                                                      : actionId;
}

/**
 * @brief Проверяет, что кнопка может слать команду, и возвращает имя действия.
 *
 * У активности — устройству, которое она включает; у устройства — только ему самому.
 */
Result<std::string> actionFor(const model::RemoteConfig& config, const ButtonOwner& owner,
                              const std::string& deviceId, const std::string& command) {
    const model::Device* device = config.findDevice(deviceId);
    if (owner.isDevice()) {
        if (config.findDevice(owner.id) == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {owner.id});
        }
        if (deviceId != owner.id) {
            return makeError(ErrorCode::Format, "device buttons send commands only to the device itself");
        }
    } else {
        const model::Activity* activity = config.findActivity(owner.id);
        if (activity == nullptr) {
            return makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        if (std::ranges::find(activity->powerOn, deviceId) == activity->powerOn.end()) {
            return makeError(ErrorCode::Format, "“%1” is not turned on in this activity — the button will not work", {device->displayName()});
        }
    }
    if (device->findCommand(command) == nullptr) {
        return makeError(ErrorCode::NotFound, "“%1” has no command “%2”", {device->displayName(), command});
    }
    return deviceId + "_" + command + "_Hold";
}

} // namespace

Result<void> ConfigDocument::setHardButton(const ButtonOwner& owner, const std::string& key,
                                           const std::string& deviceId, const std::string& command) {
    if (key.empty()) {
        return makeError(ErrorCode::Format, "no remote button specified");
    }
    std::string action;
    if (!command.empty()) {
        auto checked = actionFor(impl_->model, owner, deviceId, command);
        if (!checked) {
            return std::unexpected(std::move(checked.error()));
        }
        action = std::move(*checked);
    }
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* groups = ownerGroups(updated, owner);
        if (groups == nullptr) {
            return owner.isDevice() ? makeError(ErrorCode::NotFound, "no device %1", {owner.id})
                                    : makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        model::ControlGroup* hard = group(*groups, kHardGroup, !action.empty());
        if (hard == nullptr) {
            return {}; // кнопок нет: убирать нечего
        }
        model::Button* button = hardButton(*hard, key);
        if (action.empty()) {
            if (button != nullptr) {
                hard->buttons.erase(hard->buttons.begin() + (button - hard->buttons.data()));
                dropIfEmpty(*groups, *hard);
            }
            return {};
        }
        if (button == nullptr) {
            model::Button created;
            created.name = key;
            created.actionId = action;
            hard->buttons.push_back(created);
            return {};
        }
        button->actionId = action;
        return {};
    });
}

Result<void> ConfigDocument::moveHardButton(const ButtonOwner& owner, const std::string& fromKey,
                                            const std::string& toKey, bool copy) {
    if (fromKey == toKey) {
        return {};
    }
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* groups = ownerGroups(updated, owner);
        if (groups == nullptr) {
            return owner.isDevice() ? makeError(ErrorCode::NotFound, "no device %1", {owner.id})
                                    : makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        model::ControlGroup* hard = group(*groups, kHardGroup, false);
        if (hard == nullptr) {
            return makeError(ErrorCode::NotFound, "button %1 has no assignment", {fromKey});
        }
        model::Button* from = hardButton(*hard, fromKey);
        if (from == nullptr) {
            return makeError(ErrorCode::NotFound, "button %1 has no assignment", {fromKey});
        }
        const std::string action = from->actionId;
        model::Button* to = hardButton(*hard, toKey);
        if (to == nullptr) {
            model::Button created;
            created.name = toKey;
            created.actionId = action;
            hard->buttons.push_back(created);
            if (!copy) {
                std::erase_if(hard->buttons, [&](const model::Button& item) { return item.name == fromKey; });
            }
            return {};
        }
        if (!copy) {
            // Перенос на занятую кнопку — обмен, как у экранных: прежнее назначение не теряется.
            const std::string previous = to->actionId;
            to->actionId = action;
            from->actionId = previous;
            return {};
        }
        to->actionId = action;
        return {};
    });
}

Result<void> ConfigDocument::setSoftButton(const ButtonOwner& owner, int position,
                                           const std::string& label, const std::string& deviceId,
                                           const std::string& command) {
    if (position < 0) {
        return makeError(ErrorCode::Format, "invalid screen position");
    }
    auto action = actionFor(impl_->model, owner, deviceId, command);
    if (!action) {
        return std::unexpected(std::move(action.error()));
    }
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* groups = ownerGroups(updated, owner);
        if (groups == nullptr) {
            return owner.isDevice() ? makeError(ErrorCode::NotFound, "no device %1", {owner.id})
                                    : makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        model::ControlGroup* soft = group(*groups, kSoftGroup, true);
        model::Button* button = softButton(*soft, position);
        if (button == nullptr) {
            model::Button created;
            created.position = position;
            created.actionId = *action;
            soft->buttons.push_back(created);
            button = &soft->buttons.back();
        }
        // Подпись вместо значка; без подписи — значок, а если его нет — имя команды.
        if (!label.empty()) {
            button->icon.clear();
            button->label = label;
        } else if (button->icon.empty() && button->label.empty()) {
            button->label = command;
        }
        button->actionId = *action;
        return {};
    });
}

Result<void> ConfigDocument::setSoftButtonIcon(const ButtonOwner& owner, int position,
                                               const std::string& icon) {
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* groups = ownerGroups(updated, owner);
        if (groups == nullptr) {
            return owner.isDevice() ? makeError(ErrorCode::NotFound, "no device %1", {owner.id})
                                    : makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        model::ControlGroup* soft = group(*groups, kSoftGroup, false);
        model::Button* button = soft != nullptr ? softButton(*soft, position) : nullptr;
        if (button == nullptr) {
            return makeError(ErrorCode::NotFound, "there is no button at this screen position");
        }
        // Незнакомый значок, который уже стоит в файле, не трогаем; новый — только из имён,
        // которые знает семейство модели (пустой список — мы не можем знать).
        if (!icon.empty() && !isKnownButtonIcon(targetModel(), icon) && button->icon != icon) {
            return makeError(ErrorCode::Format, "the remote has no icon “%1”: the button would be blank", {icon});
        }
        if (icon.empty()) {
            button->icon.clear();
            if (button->label.empty()) {
                // Без значка и подписи кнопка пустая: подписываем командой.
                button->label = commandOf(button->actionId);
            }
            return {};
        }
        // Как в файлах пульта: <Label></Label><Icon>…</Icon><Position>…
        button->label.clear();
        button->icon = icon;
        return {};
    });
}

Result<void> ConfigDocument::removeSoftButton(const ButtonOwner& owner, int position) {
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* groups = ownerGroups(updated, owner);
        if (groups == nullptr) {
            return owner.isDevice() ? makeError(ErrorCode::NotFound, "no device %1", {owner.id})
                                    : makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        model::ControlGroup* soft = group(*groups, kSoftGroup, false);
        model::Button* button = soft != nullptr ? softButton(*soft, position) : nullptr;
        if (button == nullptr) {
            return makeError(ErrorCode::NotFound, "there is no button at this screen position");
        }
        soft->buttons.erase(soft->buttons.begin() + (button - soft->buttons.data()));
        dropIfEmpty(*groups, *soft);
        return {};
    });
}

Result<void> ConfigDocument::moveSoftButton(const ButtonOwner& owner, int from, int to) {
    if (to < 0) {
        return makeError(ErrorCode::Format, "invalid screen position");
    }
    if (from == to) {
        return {};
    }
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* groups = ownerGroups(updated, owner);
        if (groups == nullptr) {
            return owner.isDevice() ? makeError(ErrorCode::NotFound, "no device %1", {owner.id})
                                    : makeError(ErrorCode::NotFound, "no activity %1", {owner.id});
        }
        model::ControlGroup* soft = group(*groups, kSoftGroup, false);
        model::Button* moving = soft != nullptr ? softButton(*soft, from) : nullptr;
        if (moving == nullptr) {
            return makeError(ErrorCode::NotFound, "there is no button at this screen position");
        }
        if (model::Button* other = softButton(*soft, to)) {
            other->position = from; // место занято — меняемся
        }
        moving->position = to;
        return {};
    });
}

Result<ButtonCopyReport> ConfigDocument::copyButtons(const ButtonCopy& copy) {
    const model::RemoteConfig& config = impl_->model;
    const model::Activity* source = config.findActivity(copy.fromActivity);
    if (source == nullptr) {
        return makeError(ErrorCode::NotFound, "no activity %1", {copy.fromActivity});
    }
    // Куда — только обычные активности (кроме самой исходной); у каждой — что она включает.
    std::map<std::string, std::vector<std::string>> poweredOn;
    for (const auto& id : copy.toActivities) {
        const model::Activity* target = config.findActivity(id);
        if (target == nullptr) {
            return makeError(ErrorCode::NotFound, "no activity %1", {id});
        }
        if (target->isPowerOff()) {
            return makeError(ErrorCode::Unsupported, "the “turn everything off” activity has no buttons");
        }
        if (id != copy.fromActivity) {
            poweredOn[id] = target->powerOn;
        }
    }
    auto wanted = [](const auto& list, const auto& value) {
        return list.empty() || std::ranges::find(list, value) != list.end();
    };
    // Устройство, которому шлёт кнопка: «<устройство>_<команда>_<модификатор>».
    auto deviceOf = [](const model::Button& button) {
        return button.actionId.substr(0, button.actionId.find('_'));
    };

    // Кнопки исходной активности — копию читаем, пока она не изменена.
    const model::ControlGroup* sourceHard = nullptr;
    const model::ControlGroup* sourceSoft = nullptr;
    for (const auto& controlGroup : source->controlGroups) {
        if (controlGroup.name == kHardGroup) {
            sourceHard = &controlGroup;
        } else if (controlGroup.name == kSoftGroup) {
            sourceSoft = &controlGroup;
        }
    }

    ButtonCopyReport report;
    auto changed = detail::mutateModel(*impl_, [&](model::RemoteConfig& updated) -> Result<void> {
        for (const auto& [id, devices] : poweredOn) {
            model::Activity* target = nullptr;
            for (auto& activity : updated.activities) {
                if (activity.id == id) {
                    target = &activity;
                    break;
                }
            }
            auto works = [&](const model::Button& button) {
                return std::ranges::find(devices, deviceOf(button)) != devices.end();
            };
            bool touched = false;
            if (copy.hard && sourceHard != nullptr) {
                for (const model::Button& button : sourceHard->buttons) {
                    if (!wanted(copy.hardKeys, button.name) || !works(button)) {
                        if (wanted(copy.hardKeys, button.name)) {
                            ++report.skipped;
                        }
                        continue;
                    }
                    model::ControlGroup* hard = group(target->controlGroups, kHardGroup, true);
                    auto existing = std::ranges::find_if(hard->buttons, [&button](const model::Button& item) {
                        return item.name == button.name;
                    });
                    if (existing != hard->buttons.end() && !copy.replace) {
                        ++report.kept;
                        continue;
                    }
                    if (existing != hard->buttons.end()) {
                        const auto at = existing - hard->buttons.begin();
                        hard->buttons.insert(hard->buttons.begin() + at, button);
                        hard->buttons.erase(hard->buttons.begin() + at + 1);
                    } else {
                        hard->buttons.push_back(button);
                    }
                    ++report.hard;
                    touched = true;
                }
            }
            if (copy.soft && sourceSoft != nullptr) {
                for (const model::Button& button : sourceSoft->buttons) {
                    if (!wanted(copy.softPositions, button.position)) {
                        continue;
                    }
                    if (!works(button)) {
                        ++report.skipped;
                        continue;
                    }
                    model::ControlGroup* soft = group(target->controlGroups, kSoftGroup, true);
                    int place = button.position;
                    auto existing = std::ranges::find_if(soft->buttons,
                                                         [place](const model::Button& item) {
                                                             return item.position == place;
                                                         });
                    if (existing != soft->buttons.end() && !copy.replace) {
                        // Место занято — первое свободное.
                        place = 0;
                        while (std::ranges::any_of(soft->buttons,
                                                   [place](const model::Button& item) {
                                                       return item.position == place;
                                                   })) {
                            ++place;
                        }
                        existing = soft->buttons.end();
                    }
                    model::Button placed = button;
                    placed.position = place;
                    if (existing != soft->buttons.end()) {
                        const auto at = existing - soft->buttons.begin();
                        soft->buttons.insert(soft->buttons.begin() + at, placed);
                        soft->buttons.erase(soft->buttons.begin() + at + 1);
                    } else {
                        soft->buttons.push_back(placed);
                    }
                    ++report.soft;
                    touched = true;
                }
            }
            if (touched) {
                ++report.activities;
            }
        }
        return {};
    });
    if (!changed) {
        return std::unexpected(std::move(changed.error()));
    }
    return report;
}

int ConfigDocument::freeSoftPosition(const ButtonOwner& owner) const {
    const std::vector<model::ControlGroup>* groups = nullptr;
    if (owner.isDevice()) {
        if (const model::Device* device = impl_->model.findDevice(owner.id)) {
            groups = &device->controlGroups;
        }
    } else if (const model::Activity* activity = impl_->model.findActivity(owner.id)) {
        groups = &activity->controlGroups;
    }
    if (groups == nullptr) {
        return -1;
    }
    std::set<int> taken;
    for (const auto& controlGroup : *groups) {
        if (controlGroup.name == kSoftGroup) {
            for (const auto& button : controlGroup.buttons) {
                taken.insert(button.position);
            }
        }
    }
    int position = 0;
    while (taken.contains(position)) {
        ++position;
    }
    return position;
}

} // namespace harmony
