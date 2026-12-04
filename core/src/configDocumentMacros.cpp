/**
 * @file configDocumentMacros.cpp
 * @brief Кнопки-макросы: несколько шагов в одном ActionList (см. macro.h).
 *
 * Шаги живут в ActionLists.xml, кнопка — в UserConfiguration.xml; правка меняет оба
 * файла вместе: сначала готовится новый ActionLists.xml, затем правится кнопка, и
 * только при успехе обоих шагов документ меняется.
 */

#include "actionLists.h"
#include "configDocumentImpl.h"
#include "harmony/core/macro.h"

#include <algorithm>
#include <set>

namespace harmony {

namespace {

constexpr std::string_view kMacroMark = "_macro_";
constexpr const char* kSoftGroup = "Misc";
constexpr const char* kHardGroup = "HardButtons";

/// Шаги подходят владельцу кнопки.
Result<void> checkSteps(const model::RemoteConfig& config, const ButtonOwner& owner, const Macro& steps) {
    if (steps.empty()) {
        return makeError(ErrorCode::Format, "the macro has no steps");
    }
    const model::Activity* activity = owner.isDevice() ? nullptr : config.findActivity(owner.id);
    if (owner.isDevice() ? config.findDevice(owner.id) == nullptr : activity == nullptr) {
        return makeError(ErrorCode::NotFound, owner.isDevice() ? "no device %1" : "no activity %1", {owner.id});
    }
    for (const MacroStep& item : steps) {
        const model::Device* device = config.findDevice(item.deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {item.deviceId});
        }
        if (owner.isDevice() && item.deviceId != owner.id) {
            return makeError(ErrorCode::Format, "device buttons send commands only to the device itself");
        }
        if (item.step.kind != StateStep::Kind::Command) {
            continue;
        }
        if (activity != nullptr &&
            std::ranges::find(activity->powerOn, item.deviceId) == activity->powerOn.end()) {
            return makeError(ErrorCode::Format, "“%1” is not turned on in this activity — the button will not work",
                             {device->displayName()});
        }
        if (device->findCommand(item.step.command) == nullptr) {
            return makeError(ErrorCode::NotFound, "“%1” has no command “%2”", {device->displayName(), item.step.command});
        }
    }
    return {};
}

/// Действие кнопки сейчас (пусто — нет кнопки).
std::string currentAction(const model::RemoteConfig& config, const ButtonOwner& owner, bool soft,
                          const std::string& key, int position) {
    const auto& groups = owner.isDevice() ? config.findDevice(owner.id)->controlGroups
                                          : config.findActivity(owner.id)->controlGroups;
    for (const auto& group : groups) {
        const bool hard = group.name == kHardGroup;
        if (hard == soft) {
            continue;
        }
        for (const auto& button : group.buttons) {
            const bool match = soft ? button.position == position : button.name == key;
            if (match) {
                return button.actionId;
            }
        }
    }
    return {};
}

/// Группа кнопок владельца в модели; создаётся при необходимости (экранные — перед аппаратными).
model::ControlGroup* ensureGroup(model::RemoteConfig& config, const ButtonOwner& owner, std::string_view groupName) {
    std::vector<model::ControlGroup>* groups = nullptr;
    if (owner.isDevice()) {
        groups = &config.findDevice(owner.id)->controlGroups;
    } else {
        for (auto& activity : config.activities) {
            if (activity.id == owner.id) {
                groups = &activity.controlGroups;
                break;
            }
        }
    }
    if (groups == nullptr) {
        return nullptr; // владельца проверяет checkSteps()
    }
    auto found = std::ranges::find(*groups, groupName, &model::ControlGroup::name);
    if (found != groups->end()) {
        return &*found;
    }
    auto hard = std::ranges::find(*groups, kHardGroup, &model::ControlGroup::name);
    if (groupName == kSoftGroup && hard != groups->end()) {
        return &*groups->insert(hard, model::ControlGroup{std::string(groupName), {}});
    }
    groups->push_back(model::ControlGroup{std::string(groupName), {}});
    return &groups->back();
}

} // namespace

bool isMacroAction(std::string_view actionId) {
    const auto at = actionId.rfind(kMacroMark);
    if (at == std::string_view::npos || at == 0) {
        return false;
    }
    const std::string_view tail = actionId.substr(at + kMacroMark.size());
    return !tail.empty() && std::ranges::all_of(tail, [](char c) { return c >= '0' && c <= '9'; });
}

Result<Macro> ConfigDocument::macro(const std::string& actionId) const {
    // У 1100 определения лежат внутри UserConfiguration.xml, у 900 — в отдельном файле.
    const std::string& lists =
        impl_->actionLists.empty() ? impl_->embeddedActionLists : impl_->actionLists;
    return detail::readMacro(lists, actionId);
}

namespace {

/// Общая часть setHardMacro/setSoftMacro: шаги — в ActionLists.xml, кнопка — @p place.
Result<void> setMacro(ConfigDocument::Impl& impl, const ButtonOwner& owner, bool soft, const std::string& key,
                      int position, const std::string& label, const Macro& steps) {
    if (detail::actionStorage(impl) == ActionStorage::EmbeddedInUserConfiguration) {
        // Определения действий этого семейства лежат внутри UserConfiguration.xml: писателя нет.
        return detail::actionEditError();
    }
    if (auto checked = checkSteps(impl.model, owner, steps); !checked) {
        return checked;
    }
    if (soft && label.empty()) {
        return makeError(ErrorCode::Format, "a screen macro button needs a label");
    }
    if (!soft && key.empty()) {
        return makeError(ErrorCode::Format, "no remote button specified");
    }

    // ActionLists.xml — как он будет сохранён сейчас (с действиями всех кнопок).
    auto files = detail::currentFiles(impl);
    if (!files) {
        return std::unexpected(std::move(files.error()));
    }
    auto taken = detail::actionListNames(files->actionLists);
    if (!taken) {
        return std::unexpected(std::move(taken.error()));
    }

    // Имя: прежний макрос этой кнопки — то же; иначе первое свободное.
    std::string name = currentAction(impl.model, owner, soft, key, position);
    const std::string prefix = owner.id + std::string(kMacroMark);
    if (!isMacroAction(name) || !name.starts_with(prefix)) {
        int n = 1;
        while (taken->contains(prefix + std::to_string(n))) {
            ++n;
        }
        name = prefix + std::to_string(n);
    }
    // Шаги макроса — формат ActionLists.xml: их нет в модели документа, поэтому список
    // правится здесь, а применяется только вместе с кнопкой ниже.
    auto updated = detail::writeMacro(files->actionLists, name, steps);
    if (!updated) {
        return std::unexpected(std::move(updated.error()));
    }

    auto changed = detail::mutateModel(impl, [&](model::RemoteConfig& config) -> Result<void> {
        model::ControlGroup* group = ensureGroup(config, owner, soft ? kSoftGroup : kHardGroup);
        if (group == nullptr) {
            return makeError(ErrorCode::NotFound, owner.isDevice() ? "no device %1" : "no activity %1", {owner.id});
        }
        auto button = std::ranges::find_if(group->buttons, [&](const model::Button& item) {
            return soft ? item.position == position : item.name == key;
        });
        if (button == group->buttons.end()) {
            model::Button created;
            if (soft) {
                created.label = label;
                created.position = position;
            } else {
                created.name = key;
            }
            group->buttons.push_back(created);
            button = group->buttons.end() - 1;
        }
        if (soft) {
            button->icon.clear(); // макрос на экране — без значка
            button->label = label;
        }
        button->actionId = name;
        return {};
    });
    if (!changed) {
        return changed;
    }
    impl.actionLists = std::move(*updated);
    return {};
}

} // namespace

Result<void> ConfigDocument::setHardMacro(const ButtonOwner& owner, const std::string& key, const Macro& steps) {
    return setMacro(*impl_, owner, false, key, -1, {}, steps);
}

Result<void> ConfigDocument::setSoftMacro(const ButtonOwner& owner, int position, const std::string& label,
                                          const Macro& steps) {
    if (position < 0) {
        return makeError(ErrorCode::Format, "invalid screen position");
    }
    return setMacro(*impl_, owner, true, {}, position, label, steps);
}

} // namespace harmony
