/**
 * @file configDocumentCheck.cpp
 * @brief Проверка конфигурации и автоматическое исправление найденного.
 *
 * Проверяется то, что пульт молча не выполнит или выполнит не так:
 * - кнопки (аппаратные и экранные) шлют команду, которой у устройства нет,
 *   или удалённому устройству; две экранные кнопки на одном месте;
 * - действия при запуске активности и описания питания/входов устройства
 *   ссылаются на несуществующие команды или устройства;
 * - активность не говорит, включено ли устройство, или не включает устройство,
 *   которому шлют команды её кнопки; нет роли DEFAULT; роль у двух устройств;
 * - страница активности с кнопками без свойства, которое её включает: 1100 включает каждую
 *   страницу отдельно (замер 30.11 по настоящему config), такая страница остаётся пустой;
 * - клавиши, которых нет у модели документа, и имена-заполнители скан-кодов; skin файла
 *   не принадлежит модели документа (то же решение, что при записи);
 * - одинаковые id и имена, пустые имена, устройств больше, чем помнит пульт.
 */

#include "configDocumentImpl.h"
#include "harmony/core/buttonIcons.h"
#include "harmony/core/modelKeys.h"
#include "harmony/core/macro.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteFamily.h"
#include "harmony/core/writePolicy.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>

namespace harmony {

namespace {

constexpr const char* kHardGroup = "HardButtons";

/// Действие кнопки «<устройство>_<команда>_<модификатор>» по частям.
struct ActionRef {
    std::string device;
    std::string command;
};

ActionRef splitAction(const std::string& actionId) {
    const auto first = actionId.find('_');
    const auto last = actionId.rfind('_');
    if (first == std::string::npos) {
        return {actionId, {}};
    }
    if (last == first) {
        return {actionId.substr(0, first), actionId.substr(first + 1)};
    }
    return {actionId.substr(0, first), actionId.substr(first + 1, last - first - 1)};
}

using detail::modelParameter;

std::string lower(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return text;
}

/// Имя без пробелов по краям.
std::string trimmed(const std::string& text) {
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

/// Экранные кнопки владельца: все группы, кроме аппаратных.
std::vector<const model::Button*> softButtons(const std::vector<model::ControlGroup>& groups) {
    std::vector<const model::Button*> out;
    for (const auto& group : groups) {
        if (group.name != kHardGroup) {
            for (const auto& button : group.buttons) {
                out.push_back(&button);
            }
        }
    }
    return out;
}

std::vector<const model::Button*> hardButtons(const std::vector<model::ControlGroup>& groups) {
    std::vector<const model::Button*> out;
    for (const auto& group : groups) {
        if (group.name == kHardGroup) {
            for (const auto& button : group.buttons) {
                out.push_back(&button);
            }
        }
    }
    return out;
}

/**
 * @brief Собирает проблемы документа: по одному методу на правило.
 *
 * Порядок проверок задаёт порядок проблем: конфигурация целиком, устройства, активности,
 * клавиши модели и skin файла, ИК-данные команд, макросы, RF-бластер; в конце ошибки
 * переносятся вперёд.
 */
class Checker {
public:
    explicit Checker(const ConfigDocument& document) : document_(document), config_(document.model()) {}

    std::vector<Problem> run() {
        checkDeviceLimit();
        checkCommandsPerDeviceLimit();
        checkDisabledCommands();
        checkDuplicateIds();
        checkDeviceNames();
        checkActivityNames();
        for (const auto& device : config_.devices) {
            checkDevice(device);
        }
        for (const auto& activity : config_.activities) {
            checkActivity(activity);
        }
        checkModelKeys();
        checkModelMismatch();
        for (const auto& device : config_.devices) {
            checkIrData(device);
        }
        for (const auto& device : config_.devices) {
            checkMacros(Problem::Where::Device, device.id, device.displayName(), device.controlGroups);
        }
        for (const auto& activity : config_.activities) {
            checkMacros(Problem::Where::Activity, activity.id, activity.label, activity.controlGroups);
        }
        // Предупреждение о устройствах вне RF-бластера пока отключено (решение владельца
        // 08.12.2026): назначить устройство бластеру в программе нельзя — картой владеет
        // сам пульт, а на 900 проверка срабатывает ложно. Вернуть, когда в программе
        // появится назначение RF.
        // checkRfBlaster();
        // Сначала ошибки, внутри — порядок проверок.
        std::ranges::stable_sort(problems_, [](const Problem& a, const Problem& b) {
            return a.severity == Problem::Severity::Error && b.severity != Problem::Severity::Error;
        });
        return std::move(problems_);
    }

private:
    Problem& add(Problem::Severity severity, Problem::Where where, const std::string& id,
                 Message place, Message what) {
        Problem problem;
        problem.severity = severity;
        problem.where = where;
        problem.id = id;
        problem.place = std::move(place);
        problem.what = std::move(what);
        problems_.push_back(std::move(problem));
        return problems_.back();
    }

    Problem& error(Problem::Where where, const std::string& id, Message place, Message what) {
        return add(Problem::Severity::Error, where, id, std::move(place), std::move(what));
    }

    Problem& warning(Problem::Where where, const std::string& id, Message place, Message what) {
        return add(Problem::Severity::Warning, where, id, std::move(place), std::move(what));
    }

    [[nodiscard]] std::string deviceName(const std::string& id) const {
        const model::Device* device = config_.findDevice(id);
        return device != nullptr ? device->displayName() : id;
    }

    [[nodiscard]] bool hasCommand(const std::string& deviceId, const std::string& command) const {
        const model::Device* device = config_.findDevice(deviceId);
        return device != nullptr && device->findCommand(command) != nullptr;
    }

    // --- Конфигурация целиком -------------------------------------------------------

    /// Устройств больше, чем поддерживает модель. Число — из строки каталога, и только там,
    /// где строка называет источник: модели без числа проверка нет (правило 9).
    void checkDeviceLimit() {
        const RemoteModel* target = catalogModel(document_.targetModel().id);
        if (target == nullptr || target->maxDevices == 0) {
            return;
        }
        if (config_.devices.size() > static_cast<std::size_t>(target->maxDevices)) {
            const std::string count = std::to_string(config_.devices.size());
            const std::string limit = std::to_string(target->maxDevices);
            error(Problem::Where::Config, {}, say("The whole configuration"),
                  say("%1 devices, the remote supports %2", {count, limit}));
        }
    }

    /// Команд устройства больше, чем пульт воспроизводит. Число — из строки каталога целевой
    /// модели, и только там, где строка называет источник (правило 9). Замер 06.12 на 1100:
    /// press-индекс 172 играет / 174 молчит ≈ 87 команд press+hold на устройство. Устройства с
    /// пометкой «не отправлять на пульт» пропускаются: они и так не попадают в пакет. Если
    /// источник не «measured on remote», предупреждение говорит, что предел на этой модели не
    /// проверен (число перенесено с родственной — решение владельца 06.12).
    void checkCommandsPerDeviceLimit() {
        const RemoteModel* target = catalogModel(document_.targetModel().id);
        if (target == nullptr || target->maxCommandsPerDevice == 0) {
            return;
        }
        const bool verified = target->maxCommandsPerDeviceSource == kMeasuredOnRemoteSource;
        const std::string limit = std::to_string(target->maxCommandsPerDevice);
        for (const auto& device : config_.devices) {
            if (device.notSent) {
                continue;
            }
            const std::size_t count = device.commands.size();
            if (count <= static_cast<std::size_t>(target->maxCommandsPerDevice)) {
                continue;
            }
            const std::string countStr = std::to_string(count);
            if (verified) {
                warning(Problem::Where::Device, device.id, say(device.displayName()),
                        say("%1 commands, the remote plays only the first %2, the rest will not work",
                            {countStr, limit}));
            } else {
                warning(Problem::Where::Device, device.id, say(device.displayName()),
                        say("%1 commands, the remote may play only the first %2 — the limit is not "
                            "verified for this model, the rest may not work",
                            {countStr, limit}));
            }
        }
    }

    /// Команды, выключенные владельцем для этой модели: в пакет для пульта они не
    /// кладутся (вместе со ссылками). Предупреждение — что их N и как их включают.
    void checkDisabledCommands() {
        const std::string target = document_.targetModel().id;
        if (target.empty()) {
            return;
        }
        const std::string wanted = normalizedModelId(target);
        for (const auto& device : config_.devices) {
            if (device.notSent) {
                continue;
            }
            std::size_t count = 0;
            for (const auto& command : device.commands) {
                if (std::ranges::any_of(command.disabledFor,
                                        [&](const std::string& id) {
                                            return normalizedModelId(id) == wanted;
                                        })) {
                    ++count;
                }
            }
            if (count == 0) {
                continue;
            }
            warning(Problem::Where::Device, device.id, say(device.displayName()),
                    say("%1 commands are disabled for this remote: they will not be written to it",
                        {std::to_string(count)}));
        }
    }

    /// Id — ссылки между устройствами и активностями: повтор делает их неоднозначными.
    void checkDuplicateIds() {
        std::set<std::string> ids;
        for (const auto& device : config_.devices) {
            if (!ids.insert(device.id).second) {
                error(Problem::Where::Device, device.id, say(device.displayName()),
                      say("another device or activity has the same id %1", {device.id}));
            }
        }
        for (const auto& activity : config_.activities) {
            if (!ids.insert(activity.id).second) {
                error(Problem::Where::Activity, activity.id, say(activity.label),
                      say("another device or activity has the same id %1", {activity.id}));
            }
        }
    }

    /// На пульте видны только имена: пустые и одинаковые имена устройств путают.
    void checkDeviceNames() {
        std::map<std::string, int> deviceNames;
        for (const auto& device : config_.devices) {
            ++deviceNames[lower(trimmed(device.displayName()))];
        }
        for (const auto& device : config_.devices) {
            const std::string name = trimmed(device.displayName());
            if (name.empty()) {
                warning(Problem::Where::Device, device.id, say("Device without a name"),
                        say("the device has no name, the remote shows an empty line"));
            } else if (deviceNames[lower(name)] > 1) {
                warning(Problem::Where::Device, device.id, say(name),
                        say("another device has the same name"))
                    .fix = Problem::Fix::Rename;
            }
        }
    }

    /// То же для активностей («кнопка Off» на экране пульта не показывается и не считается).
    void checkActivityNames() {
        std::map<std::string, int> activityNames;
        for (const auto& activity : config_.activities) {
            if (!activity.isPowerOff()) {
                ++activityNames[lower(trimmed(activity.label))];
            }
        }
        for (const auto& activity : config_.activities) {
            if (activity.isPowerOff()) {
                continue;
            }
            const std::string name = trimmed(activity.label);
            if (name.empty()) {
                warning(Problem::Where::Activity, activity.id, say("Activity without a name"),
                        say("the activity has no name, the remote shows an empty line"));
            } else if (activityNames[lower(name)] > 1) {
                warning(Problem::Where::Activity, activity.id, say(name),
                        say("another activity has the same name"))
                    .fix = Problem::Fix::Rename;
            }
        }
    }

    // --- Устройство -----------------------------------------------------------------

    void checkDevice(const model::Device& device) {
        const std::string name = device.displayName();
        checkCommandNames(device, name);
        checkDeviceKeys(device, name);
        checkSoftButtons(softButtons(device.controlGroups), Problem::Where::Device, device.id, name);
        checkDeviceStates(device, name);
    }

    /// Нет команд; две одноимённые команды (кнопки ссылаются по имени — неясно, какая уйдёт).
    void checkCommandNames(const model::Device& device, const std::string& name) {
        if (device.commands.empty()) {
            warning(Problem::Where::Device, device.id, say(name),
                    say("the device has no IR commands: its buttons do nothing"));
        }
        std::set<std::string> seen;
        std::set<std::string> reported;
        for (const auto& command : device.commands) {
            if (!seen.insert(command.name).second && reported.insert(command.name).second) {
                error(Problem::Where::Device, device.id, say("%1 · %2", {name, command.name}),
                      say("two commands are called “%1”, buttons cannot tell them apart",
                          {command.name}));
            }
        }
    }

    /// Аппаратные кнопки устройства: только свои и существующие команды.
    void checkDeviceKeys(const model::Device& device, const std::string& name) {
        for (const model::Button* button : hardButtons(device.controlGroups)) {
            if (isMacroAction(button->actionId)) {
                continue; // шаги макроса проверяет checkMacros()
            }
            const ActionRef action = splitAction(button->actionId);
            if (action.device != device.id) {
                error(
                    Problem::Where::Device, device.id, say("%1 · %2", {name, button->name}),
                    say("the key sends a command to another device — device keys work only for the "
                        "device itself"))
                    .hardKey = button->name;
                problems_.back().fix = Problem::Fix::FreeHardKey;
            } else if (!hasCommand(device.id, action.command)) {
                error(Problem::Where::Device, device.id, say("%1 · %2", {name, button->name}),
                      say("the key sends “%1”, the device has no such command", {action.command}))
                    .hardKey = button->name;
                problems_.back().fix = Problem::Fix::FreeHardKey;
            }
        }
    }

    /// Питание и входы: команды, которые пульт шлёт, включая и переключая устройство.
    void checkDeviceStates(const model::Device& device, const std::string& name) {
        auto hasGroup = [](const model::DeviceState& state, std::string_view groupName) {
            return std::ranges::any_of(state.groups, [groupName](const model::StateActionGroup& group) {
                return group.name == groupName;
            });
        };

        // Прошивка (State.lua) читает RelativeActions и только иначе — DiscreteActions:
        // при обоих прямой выбор (входа, «вкл»/«выкл») молча не используется.
        for (const auto& state : device.states) {
            if (hasGroup(state, "RelativeActions") && hasGroup(state, "DiscreteActions")) {
                warning(Problem::Where::Device, device.id, say("%1 · %2", {name, state.id}),
                        say("the state has both step-by-step and direct actions: the remote uses only "
                            "the step-by-step ones, direct selection is ignored"));
            }
        }
        std::set<std::string> missing;
        for (const auto& state : device.states) {
            for (const auto& group : state.groups) {
                for (const auto& action : group.actions) {
                    for (const auto& step : action.steps) {
                        if (step.operation != "SendCommand") {
                            continue;
                        }
                        const std::string command = modelParameter(step, "Command");
                        const std::string target = modelParameter(step, "DeviceId");
                        if ((target == device.id || target.empty()) && !hasCommand(device.id, command) &&
                            missing.insert(command).second) {
                            error(Problem::Where::Device, device.id, say("%1 · power and inputs", {name}),
                                  say("power or input switching sends “%1”, the device has no such command",
                                      {command}));
                        }
                    }
                }
            }
        }
    }

    /// Экранные кнопки: несуществующая команда, две кнопки на одном месте.
    void checkSoftButtons(const std::vector<const model::Button*>& buttons, Problem::Where where,
                          const std::string& id, const std::string& name) {
        const ModelInfo target = document_.targetModel();
        const auto names = buttonIcons(target);
        std::map<int, int> positions;
        for (const model::Button* button : buttons) {
            const bool positional = button->name.empty();
            const std::string label = button->label.empty()
                ? (positional ? button->icon : button->name) : button->label;
            Message place =
                label.empty() ? say("%1 · screen %2", {name, std::to_string(button->position + 1)})
                              : say("%1 · %2", {name, label});
            if (positional && ++positions[button->position] == 2) {
                Problem& problem = warning(where, id, place,
                                           say("two screen buttons at place %1, only one is shown",
                                               {std::to_string(button->position + 1)}));
                problem.softPosition = button->position;
                problem.fix = Problem::Fix::MoveSoftButton;
            }
            if (!button->icon.empty() && !names.empty() && !isKnownButtonIcon(target, button->icon)) {
                Problem& problem = warning(where, id, place,
                                           say("the remote has no icon “%1”: the button is drawn blank",
                                               {button->icon}));
                if (positional) problem.softPosition = button->position;
            }
            // Клетка, которую целевое семейство показывает текстом: без текста показать нечего.
            if (positional && button->label.empty() &&
                cellLabelStyleOf(target.architecture) == CellLabelStyle::TextInCell) {
                warning(where, id, place,
                        say("%1 shows text in screen cells: the button has no text to show",
                            {target.id}));
            }
            if (isMacroAction(button->actionId)) {
                continue; // шаги макроса проверяет checkMacros()
            }
            const ActionRef action = splitAction(button->actionId);
            if (config_.findDevice(action.device) == nullptr) {
                Problem& problem =
                    error(where, id, place, say("the screen button sends to a deleted device"));
                if (positional) {
                    problem.softPosition = button->position;
                    problem.fix = Problem::Fix::RemoveSoftButton;
                }
            } else if (!hasCommand(action.device, action.command)) {
                Problem& problem = error(where, id, place,
                                         say("the screen button sends “%1”, %2 has no such command",
                                             {action.command, deviceName(action.device)}));
                if (positional) {
                    problem.softPosition = button->position;
                    problem.fix = Problem::Fix::RemoveSoftButton;
                }
            }
        }
    }

    // --- Модель документа (C1, C4) --------------------------------------------------

    // Имя клавиши доказано моделью — решение `keyIsModelName()` (modelKeys, K4/C1/C4).

    /**
     * @brief Назначенные физические клавиши, которых нет у модели документа (Q5).
     *
     * Предупреждение только когда список клавиш исчерпывающий: при неполной таблице отсутствие
     * имени ничего не утверждает. Ядро не видит содержимое профиля — решают таблицы семейства,
     * надписи по модели и сама конфигурация. Имя вне словаря (пометка скан-кода) — заполнитель,
     * о нём говорится отдельно и независимо от полноты списка: для одного имени одно
     * предупреждение.
     */
    void checkModelKeys() {
        const ModelInfo model = document_.targetModel();
        const ModelKeys keys = modelKeys(model, {}, {}, &config_);
        const auto missing = keysMissingOnModel(keys, config_);
        const auto checkOwner = [&](Problem::Where where, const std::string& id,
                                    const std::string& name,
                                    const std::vector<model::ControlGroup>& groups) {
            for (const model::Button* button : hardButtons(groups)) {
                const std::string key = button->name;
                if (key.empty()) {
                    continue;   // экранные кнопки: имени клавиши здесь нет
                }
                if (isTemporaryZoneName(key)) {
                    warning(where, id, say("%1 · %2", {name, key}),
                            say("%1: temporary name, choose one from the list", {key}))
                        .hardKey = key;
                    continue;   // про заполнитель говорим один раз
                }
                if (std::ranges::find(missing, key) != missing.end()) {
                    warning(where, id, say("%1 · %2", {name, key}),
                            say("the model has no key “%1”: the assignment will not work", {key}))
                        .hardKey = key;
                }
            }
        };
        for (const auto& device : config_.devices) {
            checkOwner(Problem::Where::Device, device.id, device.displayName(), device.controlGroups);
        }
        for (const auto& activity : config_.activities) {
            checkOwner(Problem::Where::Activity, activity.id, activity.label, activity.controlGroups);
        }
    }

    /// Skin файла не принадлежит модели документа — решение `skinBelongs()` (W1, C4).
    /// Проверка называет обе величины (правило 18) и сообщает о противоречии независимо от
    /// права записи: формат, который на пульт не пишется, не отменяет факт об identity файла.
    void checkModelMismatch() {
        // У хаба нет identity: сравнивать skin файла не с чем, иначе документ хаба получал бы
        // предупреждение о 900 по умолчанию (I5).
        if (!document_.backend()->capabilities().identityKnown) {
            return;
        }
        const ModelInfo model = document_.targetModel();
        const int skin = document_.identity().skin;
        if (!model.known || skinBelongs(model, skin)) {
            return;  // без модели — только общие проверки (Q3)
        }
        const std::string value = std::to_string(skin);
        const auto* bySkin = catalogModelBySkin(skin);
        if (bySkin != nullptr) {
            warning(Problem::Where::Config, model.id, say("The whole configuration"),
                    say("file skin %1 belongs to model %2, the document targets %3",
                        {value, std::string(bySkin->id), model.id}));
        } else {
            warning(Problem::Where::Config, model.id, say("The whole configuration"),
                    say("file skin %1 does not belong to model %2", {value, model.id}));
        }
    }

    // --- Активность -----------------------------------------------------------------

    void checkActivity(const model::Activity& activity) {
        const std::string& name = activity.label;
        std::set<std::string> used;    // устройства, которым шлют команды кнопки
        std::set<std::string> powered; // устройства, которые активность включает
        std::set<std::string> listed;  // устройства, про которые сказано «вкл» или «выкл»
        if (!activity.isPowerOff()) {
            checkActivityButtons(activity, name, used);
        }
        checkActivityPages(activity, name);
        checkStartSteps(activity, name);
        checkPowerLists(activity, name, powered, listed);
        if (!activity.isPowerOff()) {
            checkRoles(activity, name);
        }
        checkPowerMap(activity, name, listed);
        checkUsedDevices(activity, name, used, powered);
    }

    /// Кнопки активности; @p used пополняется устройствами, которым они шлют команды.
    void checkActivityButtons(const model::Activity& activity, const std::string& name,
                              std::set<std::string>& used) {
        const std::string& id = activity.id;
        const auto hard = hardButtons(activity.controlGroups);
        const auto soft = softButtons(activity.controlGroups);
        for (const model::Button* button : hard) {
            if (isMacroAction(button->actionId)) {
                continue; // шаги макроса проверяет checkMacros()
            }
            const ActionRef action = splitAction(button->actionId);
            const Message place = say("%1 · %2", {name, button->name});
            if (config_.findDevice(action.device) == nullptr) {
                Problem& problem = error(Problem::Where::Activity, id, place,
                                         say("the key sends to a deleted device"));
                problem.hardKey = button->name;
                problem.fix = Problem::Fix::FreeHardKey;
                continue;
            }
            used.insert(action.device);
            if (!hasCommand(action.device, action.command)) {
                Problem& problem = error(Problem::Where::Activity, id, place,
                                         say("the key sends “%1”, %2 has no such command",
                                             {action.command, deviceName(action.device)}));
                problem.hardKey = button->name;
                problem.fix = Problem::Fix::FreeHardKey;
            }
        }
        for (const model::Button* button : soft) {
            const ActionRef action = splitAction(button->actionId);
            if (config_.findDevice(action.device) != nullptr) {
                used.insert(action.device);
            }
        }
        checkSoftButtons(soft, Problem::Where::Activity, id, name);
        if (hard.empty() && soft.empty()) {
            warning(Problem::Where::Activity, id, say(name),
                    say("the activity has no buttons: it only switches devices"));
        }
    }

    /// Страницы активности: 1100 включает каждую страницу своим свойством
    /// `ControlGroup_<страница>` — по одному на страницу с кнопками (замер 30.11 по
    /// настоящему config 1100). Страница без этого свойства на пульте остаётся пустой.
    /// Семейство, которое читает общие флаги, постраничных свойств не имеет.
    void checkActivityPages(const model::Activity& activity, const std::string& name) {
        if (pagePropertyStyleOf(document_.targetModel().architecture) !=
            PagePropertyStyle::PerGroupFlags) {
            return;
        }
        for (const auto& group : activity.controlGroups) {
            if (group.buttons.empty()) {
                continue;
            }
            const std::string key = "ControlGroup_" + group.name;
            if (std::ranges::find(activity.properties, key, &model::Property::first) !=
                activity.properties.end()) {
                continue;
            }
            warning(Problem::Where::Activity, activity.id, say("%1 · %2", {name, group.name}),
                    say("page %1 has buttons, but no property enables it: "
                        "the remote shows an empty page", {group.name}));
        }
    }

    /// Шаги запуска: команды несуществующим устройствам и командам.
    void checkStartSteps(const model::Activity& activity, const std::string& name) {
        bool reported = false;
        for (const auto& step : activity.steps) {
            const std::string device = modelParameter(step, "DeviceId");
            if (device.empty() || reported) {
                continue;
            }
            if (config_.findDevice(device) == nullptr) {
                error(Problem::Where::Activity, activity.id, say("%1 · start", {name}),
                      say("a start step is addressed to a device that was deleted"))
                    .fix = Problem::Fix::RemoveBrokenSteps;
                reported = true;
            } else if (step.operation == "SendCommand" &&
                       !hasCommand(device, modelParameter(step, "Command"))) {
                error(Problem::Where::Activity, activity.id, say("%1 · start", {name}),
                      say("a start step sends “%1”, %2 has no such command",
                          {modelParameter(step, "Command"), deviceName(device)}))
                    .fix = Problem::Fix::RemoveBrokenSteps;
                reported = true;
            }
        }
    }

    /**
     * @brief Питание: кого активность включает и выключает; удалённые устройства — одна ошибка.
     * @param powered [out] Включаемые существующие устройства.
     * @param listed [out] Все устройства из списков «вкл» и «выкл».
     */
    void checkPowerLists(const model::Activity& activity, const std::string& name,
                         std::set<std::string>& powered, std::set<std::string>& listed) {
        bool reportedDeleted = false;
        auto deleted = [&](const std::string& device, Message what) {
            if (config_.findDevice(device) == nullptr) {
                if (!reportedDeleted) {
                    error(Problem::Where::Activity, activity.id, say("%1 · power", {name}), std::move(what))
                        .fix = Problem::Fix::RemoveDeleted;
                    reportedDeleted = true;
                }
                return true;
            }
            return false;
        };
        for (const auto& device : activity.powerOn) {
            listed.insert(device);
            if (!deleted(device, say("switches on a device that was deleted"))) {
                powered.insert(device);
            }
        }
        for (const auto& device : activity.powerOff) {
            listed.insert(device);
            deleted(device, say("switches off a device that was deleted"));
        }
    }

    /// Роли: DEFAULT есть в каждой активности, роль — у одного существующего устройства.
    void checkRoles(const model::Activity& activity, const std::string& name) {
        const std::string& id = activity.id;
        std::set<std::string> roles;
        for (const auto& role : activity.roles) {
            if (!roles.insert(role.name).second) {
                error(Problem::Where::Activity, id, say("%1 · %2", {name, role.name}),
                      say("the role is given to more than one device"));
            }
            if (config_.findDevice(role.deviceId) == nullptr) {
                error(Problem::Where::Activity, id, say("%1 · %2", {name, role.name}),
                      say("the role belongs to a device that was deleted"))
                    .fix = Problem::Fix::RemoveDeleted;
            }
        }
        if (!roles.contains("DEFAULT")) {
            warning(Problem::Where::Activity, id, say("%1 · DEFAULT", {name}),
                    say("no device has the main role (DEFAULT): keys without an assignment do "
                        "nothing"));
        }
    }

    /// Каждое устройство: включено или выключено (иначе пульт не знает, что с ним делать).
    void checkPowerMap(const model::Activity& activity, const std::string& name,
                       const std::set<std::string>& listed) {
        std::vector<std::string> unset;
        for (const auto& device : config_.devices) {
            if (!listed.contains(device.id)) {
                unset.push_back(device.displayName());
            }
        }
        if (!unset.empty()) {
            std::string list;
            for (const auto& device : unset) {
                list += (list.empty() ? "" : ", ") + device;
            }
            warning(Problem::Where::Activity, activity.id, say("%1 · power", {name}),
                    say("not set whether these devices are on or off: %1", {list}))
                .fix = Problem::Fix::CompletePowerMap;
        }
    }

    /**
     * @brief Входы, которых нет у устройства; устройства, которым шлют команды, но не включают.
     * @param used Устройства кнопок; пополняется устройствами из входов активности.
     */
    void checkUsedDevices(const model::Activity& activity, const std::string& name, std::set<std::string>& used,
                          const std::set<std::string>& powered) {
        const std::string& id = activity.id;
        for (const auto& [device, input] : activity.inputs) {
            const model::Device* target = config_.findDevice(device);
            if (target != nullptr && !target->inputs.empty() &&
                std::ranges::find(target->inputs, input) == target->inputs.end()) {
                warning(Problem::Where::Activity, id, say("%1 · inputs", {name}),
                        say("switches %1 to input “%2”, which the device does not have",
                            {target->displayName(), input}));
            }
            if (target != nullptr) {
                used.insert(device);
            }
        }
        for (const auto& device : used) {
            const model::Device* target = config_.findDevice(device);
            if (target != nullptr && target->powerControlled && !powered.contains(device)) {
                Problem& problem =
                    warning(Problem::Where::Activity, id, say("%1 · power", {name}),
                            say("%1 is used by the activity but not switched on by it",
                                {target->displayName()}));
                problem.fix = Problem::Fix::PowerOnDevice;
                problem.fixDevice = device;
            }
        }
    }

    // --- ИК-данные, макросы, RF -----------------------------------------------------

    /**
     * @brief ИК-данные команд устройства: сигнал собирается и не пуст.
     *
     * Документ хаба можно править без ИК-кодов: их нет у команд Bluetooth, сети и Home Assistant,
     * а у ИК-команд стокового хаба есть только имя — там одно предупреждение на устройство.
     * На 900 команда без кода не сработает.
     */
    void checkIrData(const model::Device& device) {
        const bool hubDocument = document_.backend()->format() == ConfigFormat::Hub;
        std::vector<std::string> withoutCode;
        for (const auto& command : device.commands) {
            if (hubDocument && command.code.empty()) {
                // Команду без ИК-данных нечего исполнять: таблицы IrProto/SsIr здесь ни при чём.
                if (command.transport == model::Transport::Ir || command.transport == model::Transport::Unknown) {
                    withoutCode.push_back(command.name);
                }
                continue;
            }
            const Message place = say("%1 · %2", {device.displayName(), command.name});
            auto details = document_.commandDetails(device.id, command.name);
            if (!details || details->signal.durations.empty()) {
                error(Problem::Where::Device, device.id, place,
                      details ? say("the command produces an empty IR signal") : details.error());
            } else if (details->learned && !details->deviceSequence && details->decoded &&
                       (details->decoded->protocol.starts_with("RC5") || details->decoded->protocol.starts_with("RC6"))) {
                // Записанный сигнал — с одним значением бита переключения: два нажатия
                // подряд устройство примет за удержание.
                warning(Problem::Where::Device, device.id, place,
                        say("%1 is stored as a recorded signal: its toggle bit never changes, so the "
                            "device may take two presses in a row for one long press",
                            {details->decoded->protocol}));
            }
        }
        if (!withoutCode.empty()) {
            // Одно предупреждение на устройство, а не ошибка на каждую команду.
            warning(Problem::Where::Device, device.id, say(device.displayName()),
                    say("%1 of %2 commands have no IR code yet; pick the device model in the IR database",
                        {std::to_string(withoutCode.size()), std::to_string(device.commands.size())}));
        }
    }

    /// Кнопки-макросы: шаги шлют существующие команды существующим устройствам (одна ошибка на кнопку).
    void checkMacros(Problem::Where where, const std::string& ownerId, const std::string& ownerName,
                     const std::vector<model::ControlGroup>& groups) {
        for (const auto& group : groups) {
            for (const auto& button : group.buttons) {
                if (!isMacroAction(button.actionId)) {
                    continue;
                }
                std::optional<Message> what;
                const auto steps = document_.macro(button.actionId);
                if (!steps) {
                    what = say("the button runs a macro that is missing from ActionLists.xml");
                } else {
                    for (const MacroStep& step : *steps) {
                        const model::Device* device = config_.findDevice(step.deviceId);
                        if (device == nullptr) {
                            what = say("a macro step is addressed to a device that was deleted");
                        } else if (step.step.kind == StateStep::Kind::Command &&
                                   device->findCommand(step.step.command) == nullptr) {
                            what = say("a macro step sends “%1”, %2 has no such command",
                                       {step.step.command, device->displayName()});
                        }
                        if (what) {
                            break;
                        }
                    }
                }
                if (!what) {
                    continue;
                }
                const std::string title = !button.name.empty() ? button.name : button.label;
                Problem& problem = error(where, ownerId, say("%1 · %2", {ownerName, title}), std::move(*what));
                if (!button.name.empty()) {
                    problem.hardKey = button.name;
                    problem.fix = Problem::Fix::FreeHardKey;
                }
            }
        }
    }

    /// Устройства, не назначенные RF-бластеру пульта, у которого он есть.
    void checkRfBlaster() {
        for (const std::string& id : document_.devicesOutsideRf()) {
            const model::Device* device = config_.findDevice(id);
            warning(Problem::Where::Device, id, say(device != nullptr ? device->displayName() : id),
                    say("the remote has an RF blaster, but this device is not assigned to it: commands go "
                        "from the remote's front IR. Assign it on the remote: Options → RF Receiver Settings"));
        }
    }

    const ConfigDocument& document_;
    const model::RemoteConfig& config_;
    std::vector<Problem> problems_;
};

/// Кнопки владельца проблемы в модели; пусто — владельца нет.
std::vector<model::ControlGroup>* ownerGroups(model::RemoteConfig& config, const Problem& problem) {
    if (problem.where == Problem::Where::Device) {
        model::Device* device = config.findDevice(problem.id);
        return device != nullptr ? &device->controlGroups : nullptr;
    }
    for (auto& activity : config.activities) {
        if (activity.id == problem.id) {
            return &activity.controlGroups;
        }
    }
    return nullptr;
}

/// Активность проблемы в модели; пусто — активности нет.
model::Activity* ownerActivity(model::RemoteConfig& config, const Problem& problem) {
    for (auto& activity : config.activities) {
        if (activity.id == problem.id) {
            return &activity;
        }
    }
    return nullptr;
}

/// Экранные группы владельца: все, кроме аппаратных.
std::vector<model::ControlGroup*> softGroups(std::vector<model::ControlGroup>& groups) {
    std::vector<model::ControlGroup*> out;
    for (auto& group : groups) {
        if (group.name != kHardGroup) {
            out.push_back(&group);
        }
    }
    return out;
}

/// Исправлять нечего: проблему уже убрала другая правка.
Result<void> alreadyGone() {
    return makeError(ErrorCode::NotFound, "the problem is already gone");
}

/// Кнопка шлёт существующую команду существующему устройству.
bool commandExists(const model::RemoteConfig& config, const std::string& actionId) {
    const ActionRef action = splitAction(actionId);
    const model::Device* device = config.findDevice(action.device);
    return device != nullptr && device->findCommand(action.command) != nullptr;
}

/// Fix::RemoveSoftButton: убрать последнюю кнопку на этом месте, команды которой не существует.
Result<void> fixRemoveSoftButton(ConfigDocument::Impl& impl, const Problem& problem) {
    const model::RemoteConfig& config = impl.model;
    return detail::mutateModel(impl, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* owner = ownerGroups(updated, problem);
        if (owner == nullptr) {
            return alreadyGone();
        }
        const auto groups = softGroups(*owner);
        for (auto it = groups.rbegin(); it != groups.rend(); ++it) {
            auto& group = **it;
            for (std::size_t index = group.buttons.size(); index-- > 0;) {
                if (group.buttons[index].position == problem.softPosition &&
                    !commandExists(config, group.buttons[index].actionId)) {
                    group.buttons.erase(group.buttons.begin() + static_cast<std::ptrdiff_t>(index));
                    if (group.buttons.empty()) {
                        // Пустую группу писатель не показывает: в модели её тоже нет.
                        owner->erase(std::ranges::find_if(*owner,
                                                          [&group](const model::ControlGroup& item) {
                                                              return &item == &group;
                                                          }));
                    }
                    return {};
                }
            }
        }
        return alreadyGone();
    });
}

/// Fix::MoveSoftButton: вторую кнопку на этом месте — на место @p free.
Result<void> fixMoveSoftButton(ConfigDocument::Impl& impl, const Problem& problem, int free) {
    return detail::mutateModel(impl, [&](model::RemoteConfig& updated) -> Result<void> {
        std::vector<model::ControlGroup>* owner = ownerGroups(updated, problem);
        if (owner == nullptr) {
            return alreadyGone();
        }
        int seen = 0;
        for (model::ControlGroup* group : softGroups(*owner)) {
            for (auto& button : group->buttons) {
                if (button.position == problem.softPosition && ++seen == 2) {
                    button.position = free;
                    return {};
                }
            }
        }
        return alreadyGone();
    });
}

/// Fix::RemoveBrokenSteps: убрать шаги запуска удалённым устройствам и несуществующих команд.
Result<void> fixRemoveBrokenSteps(ConfigDocument::Impl& impl, const Problem& problem) {
    const model::RemoteConfig& config = impl.model;
    return detail::mutateModel(impl, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Activity* activity = ownerActivity(updated, problem);
        if (activity == nullptr) {
            return alreadyGone();
        }
        int removed = 0;
        for (auto step = activity->steps.begin(); step != activity->steps.end();) {
            const std::string device = detail::modelParameter(*step, "DeviceId");
            const model::Device* target = config.findDevice(device);
            const bool broken = !device.empty() &&
                                (target == nullptr ||
                                 (step->operation == "SendCommand" &&
                                  target->findCommand(detail::modelParameter(*step, "Command")) == nullptr));
            if (broken) {
                step = activity->steps.erase(step);
                ++removed;
            } else {
                ++step;
            }
        }
        if (removed == 0) {
            return alreadyGone();
        }
        // Входы активности — производные от шагов: их нужно пересобрать.
        detail::syncActivityInputs(*activity);
        return Result<void>{};
    });
}

/// Fix::RemoveDeleted: убрать из питания и ролей активности устройства, которых нет.
Result<void> fixRemoveDeleted(ConfigDocument::Impl& impl, const Problem& problem) {
    const model::RemoteConfig& config = impl.model;
    return detail::mutateModel(impl, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Activity* activity = ownerActivity(updated, problem);
        if (activity == nullptr) {
            return alreadyGone();
        }
        int removed = 0;
        auto drop = [&](std::vector<std::string>& list) {
            for (auto it = list.begin(); it != list.end();) {
                if (config.findDevice(*it) == nullptr) {
                    it = list.erase(it);
                    ++removed;
                } else {
                    ++it;
                }
            }
        };
        drop(activity->powerOn);
        drop(activity->powerOff);
        for (auto role = activity->roles.begin(); role != activity->roles.end();) {
            if (config.findDevice(role->deviceId) == nullptr) {
                role = activity->roles.erase(role);
                ++removed;
            } else {
                ++role;
            }
        }
        return removed == 0 ? alreadyGone() : Result<void>{};
    });
}

/// Fix::CompletePowerMap: устройства, про которые активность молчит, — выключить.
Result<void> fixCompletePowerMap(ConfigDocument::Impl& impl, const Problem& problem) {
    const model::RemoteConfig& config = impl.model;
    return detail::mutateModel(impl, [&](model::RemoteConfig& updated) -> Result<void> {
        model::Activity* activity = ownerActivity(updated, problem);
        if (activity == nullptr) {
            return makeError(ErrorCode::NotFound, "no activity %1", {problem.id});
        }
        for (const auto& device : config.devices) {
            if (std::ranges::find(activity->powerOn, device.id) == activity->powerOn.end() &&
                std::ranges::find(activity->powerOff, device.id) == activity->powerOff.end()) {
                activity->powerOff.push_back(device.id);
            }
        }
        return {};
    });
}

/// Fix::Rename для активности: «Имя (2)», «Имя (3)»… — первое, которого нет у других активностей.
std::string uniqueActivityLabel(const model::RemoteConfig& config, const model::Activity& activity) {
    const std::string base = trimmed(activity.label);
    auto taken = [&](const std::string& candidate) {
        return std::ranges::any_of(config.activities, [&](const model::Activity& other) {
            return other.id != activity.id && lower(trimmed(other.label)) == lower(candidate);
        });
    };
    std::string label = base;
    for (int n = 2; taken(label); ++n) {
        label = base + " (" + std::to_string(n) + ")";
    }
    return label;
}

} // namespace

std::size_t countProblems(const std::vector<Problem>& problems, Problem::Severity severity) {
    return static_cast<std::size_t>(std::ranges::count_if(
        problems, [severity](const Problem& p) { return p.severity == severity; }));
}

std::vector<Problem> ConfigDocument::check() const {
    return Checker(*this).run();
}

Result<void> ConfigDocument::fixProblem(const Problem& problem) {
    const model::RemoteConfig& config = impl_->model;
    const ButtonOwner owner = problem.where == Problem::Where::Device
                                  ? ButtonOwner::device(problem.id)
                                  : ButtonOwner::activity(problem.id);
    switch (problem.fix) {
    case Problem::Fix::None:
        return makeError(ErrorCode::Unsupported, "this problem has to be fixed by hand");
    case Problem::Fix::FreeHardKey:
        return setHardButton(owner, problem.hardKey, {}, {});
    case Problem::Fix::RemoveSoftButton:
        return fixRemoveSoftButton(*impl_, problem);
    case Problem::Fix::MoveSoftButton:
        return fixMoveSoftButton(*impl_, problem, freeSoftPosition(owner));
    case Problem::Fix::RemoveBrokenSteps:
        return fixRemoveBrokenSteps(*impl_, problem);
    case Problem::Fix::RemoveDeleted:
        return fixRemoveDeleted(*impl_, problem);
    case Problem::Fix::CompletePowerMap:
        return fixCompletePowerMap(*impl_, problem);

    case Problem::Fix::PowerOnDevice: {
        const model::Activity* activity = config.findActivity(problem.id);
        if (activity == nullptr) {
            return makeError(ErrorCode::NotFound, "no activity %1", {problem.id});
        }
        ActivityDraft draft = draftOf(*activity);
        if (std::ranges::find(draft.devices, problem.fixDevice) == draft.devices.end()) {
            draft.devices.push_back(problem.fixDevice);
        }
        return updateActivity(problem.id, draft, false);
    }

    case Problem::Fix::Rename:
        if (problem.where == Problem::Where::Device) {
            const model::Device* device = config.findDevice(problem.id);
            if (device == nullptr) {
                return makeError(ErrorCode::NotFound, "no device %1", {problem.id});
            }
            return setDeviceLabel(problem.id, detail::uniqueLabel(config, trimmed(device->displayName())));
        }
        if (const model::Activity* activity = config.findActivity(problem.id)) {
            return setActivityLabel(problem.id, uniqueActivityLabel(config, *activity));
        }
        return makeError(ErrorCode::NotFound, "no activity %1", {problem.id});
    }
    return makeError(ErrorCode::Unsupported, "this problem has to be fixed by hand");
}

Result<std::size_t> ConfigDocument::fixAll() {
    // Исправление одной проблемы меняет другие, поэтому после каждого — проверка заново.
    // Не получившиеся запоминаются, чтобы не повторять их бесконечно.
    std::size_t fixed = 0;
    std::set<std::string> failed;
    std::set<std::string> attempted;
    auto key = [](const Problem& p) {
        return std::to_string(static_cast<int>(p.fix)) + '|' + p.id + '|' + p.hardKey + '|' +
               std::to_string(p.softPosition) + '|' + p.fixDevice + '|' + p.what.message;
    };
    for (int guard = 0; guard < 1000; ++guard) {
        const auto problems = check();
        const auto next = std::ranges::find_if(
            problems, [&](const Problem& p) { return p.fixable() && !failed.contains(key(p)); });
        if (next == problems.end()) {
            break;
        }
        const std::string id = key(*next);
        if (!attempted.insert(id).second) {
            failed.insert(id); // «исправили», а проблема осталась — больше не трогаем
            continue;
        }
        if (fixProblem(*next)) {
            ++fixed;
        } else {
            failed.insert(id);
        }
    }
    return fixed;
}

} // namespace harmony
