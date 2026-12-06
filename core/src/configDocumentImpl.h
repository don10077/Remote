#pragma once

/**
 * @file configDocumentImpl.h
 * @brief Внутреннее устройство ConfigDocument, общее для его файлов реализации.
 */

#include "harmony/core/configDocument.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/irTables.h"
#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/formats/zipArchive.h"
#include "harmony/core/remoteFamily.h"


#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>

namespace harmony {

namespace detail {

/// Двоичная таблица из папки конфигурации.
struct TableFile {
    bool present = false;                   ///< Файл есть (прочитан или создан)
    std::optional<formats::IrTable> table;  ///< Разобранная таблица; nullopt — формат не понят
    formats::Bytes raw;                     ///< Исходные байты, если таблица не разобрана
    std::optional<Error> error;             ///< Почему не разобрана
};

/// SsIr.bin пульта с Device Sequence: записанные последовательности команд.
struct SequenceFile {
    bool present = false;                          ///< Файл есть
    std::optional<formats::SsirSequences> table;   ///< Разобранные последовательности; nullopt — формат не понят
    formats::Bytes raw;                            ///< Исходные байты, если таблица не разобрана
    std::optional<Error> error;                    ///< Почему не разобрана
};

/// Таблицы ИК-данных документа.
struct IrData {
    TableFile irProto;    ///< IrProto.bin — протоколы
    TableFile ssIr;       ///< SsIr.bin — сырые коды 900
    SequenceFile sequences; ///< SsIr.bin — последовательности Device Sequence (1100)
};

/// Ошибка «ИК-данные Device Sequence нельзя менять»: писателя последовательностей ещё нет.
[[nodiscard]] std::unexpected<Error> sequenceEditError();

/// Ошибка «определения действий этого семейства лежат в UserConfiguration.xml»: писателя нет.
[[nodiscard]] inline std::unexpected<Error> actionEditError() {
    return makeError(ErrorCode::Unsupported,
                     "this configuration stores action definitions inside UserConfiguration.xml: "
                     "macros cannot be created yet");
}

/// Путь в UTF-8 для сообщений об ошибках (на Windows path::string() портит кириллицу).
[[nodiscard]] std::string pathToUtf8(const std::filesystem::path& path);

/// Конфигурация, открытая из .EZHex: заголовок контейнера и весь архив.
struct Package {
    std::string header;               ///< Заголовок .EZHex (сохраняется как был)
    formats::RemoteIdentity identity; ///< Для какого пульта
    formats::ZipArchive archive;      ///< Все файлы пульта, включая platformconfig и скрипты
    bool fromPacket = false;          ///< Архив прочитан из файла; иначе его собрала программа
};

} // namespace detail

/**
 * @brief Содержимое документа.
 *
 * Таблицы и архив неизменяемы и разделяются со снимками отмены: правка собирает
 * новую копию и подменяет указатель, поэтому снимок не копирует их целиком.
 */
struct ConfigDocument::Impl {
    model::RemoteConfig model;    ///< Главное содержимое: из него строится XML
    ImportReport importReport;    ///< Предупреждения импорта; не свойства проекта
    std::string name;             ///< Имя для показа
    std::filesystem::path folder; ///< Папка на диске; пусто — не папка
    std::filesystem::path ezhexFile; ///< Файл .EZHex на диске; пусто — не файл
    std::filesystem::path projectFile; ///< Полный редактируемый проект JSON.
    bool importedFromBinary = false; ///< Исходный дамп при обычном «Сохранить» не заменяется проектом
    std::string actionLists;      ///< Прочитанный ActionLists.xml; пусто — файла не было
    /// <ActionList> внутри UserConfiguration.xml (семейство 1100); пусто — их нет.
    /// Документ хранит определения отдельно от модели, как и текст ActionLists.xml.
    std::string embeddedActionLists;
    bool actionListsFromSource = false; ///< Файл был в источнике: содержимое сохраняет его данные
    /// IrProto.bin и SsIr.bin; не nullptr
    std::shared_ptr<const detail::IrData> ir = std::make_shared<const detail::IrData>();
    std::shared_ptr<const detail::Package> package; ///< Если открыт из .EZHex; nullptr — нет
    /// Вид ConfigBackend на этот Impl; создаётся вместе с документом, адрес Impl не меняется.
    std::unique_ptr<const ConfigBackend> backend;
};

struct ConfigDocument::Snapshot::Data {
    model::RemoteConfig model; ///< Состояние модели на момент снимка
    std::string embeddedActionLists; ///< Встроенные определения действий
    std::shared_ptr<const detail::IrData> ir;
    std::string actionLists;
    std::shared_ptr<const detail::Package> package;
};

namespace detail {

/// Целевая модель документа: свойство HarmonyTargetRemote, иначе модель по skin из identity.
[[nodiscard]] std::string targetRemoteOf(const ConfigDocument::Impl& impl);
[[nodiscard]] ModelInfo targetModel(const ConfigDocument::Impl& impl);
/// Где документ хранит определения действий — по семейству целевой модели (D2.2).
[[nodiscard]] ActionStorage actionStorage(const ConfigDocument::Impl& impl);
/// Пишется ли ActionLists.xml: файл был в источнике, либо его создаёт программа и семейство
/// хранит определения действий в файле (D2.2).
[[nodiscard]] bool writesActionLists(const ConfigDocument::Impl& impl);

inline constexpr const char* kMigrationDraftProperty = "HarmonyMigrationDraft";
/// Проект переноса без данных конкретного экземпляра пульта.
inline bool isMigrationDraft(const model::RemoteConfig& config) {
    return config.property(kMigrationDraftProperty) == "true";
}

/**
 * @brief Формат источника по модели.
 *
 * Формат — решение читателя (I1), а не данные файла: он живёт в поле модели, поэтому переживает
 * сохранение в папку или .EZHex, отмену и replaceContent() без отдельного состояния.
 */
[[nodiscard]] ConfigFormat sourceFormat(const model::RemoteConfig& model);

/// Вид ConfigBackend на документ (xmlConfigBackend.cpp).
[[nodiscard]] std::unique_ptr<const ConfigBackend> makeBackend(const ConfigDocument::Impl& impl);

/// Имена команд каждого устройства, которые целевая модель не воспроизведёт: сверх
/// предела каталога `maxCommandsPerDevice`. Устройства «не отправлять на пульт» не
/// участвуют — они убираются из пакета целиком. Пусто — исключать нечего.
[[nodiscard]] std::map<std::string, std::set<std::string>> commandsExcludedFor(
    const model::RemoteConfig& config, std::string_view targetModel);

/// Убирает исключённые команды и все ссылки на них из модели документа: кнопки
/// устройств и активностей, шаги состояний и активностей, цифровую клавиатуру,
/// шаги макросов (мёртвые макросы теряют кнопки). Только для копии — исходный
/// документ не меняется (configDocumentTrim.cpp).
[[nodiscard]] Result<void> removeExcludedCommands(
    ConfigDocument::Impl& impl, const std::map<std::string, std::set<std::string>>& excluded);

/**
 * @brief Текст UserConfiguration.xml для записи и показа.
 *
 * Модель — единственное внутреннее представление, текст всегда собирается форматом
 * `formats::writeUserConfiguration()`; для 1100 в конец корня добавляются встроенные
 * определения действий из `Impl::embeddedActionLists`.
 */
[[nodiscard]] std::string xmlText(const ConfigDocument::Impl& impl);

/// Параметр шага по имени; пусто — параметра нет.
inline std::string modelParameter(const model::ActionStep& step, const std::string& name) {
    for (const auto& [key, value] : step.parameters) {
        if (key == name) {
            return value;
        }
    }
    return {};
}

/**
 * @brief Пересобирает входы активности из её шагов.
 *
 * Вход — это шаг SetValue с State=Input, поэтому он не отдельная запись файла, а
 * производное от шагов поле. После правки шагов на модели его нужно обновить так же,
 * как это делает разбор файла.
 */
inline void syncActivityInputs(model::Activity& activity) {
    activity.inputs.clear();
    for (const auto& step : activity.steps) {
        if (step.operation != "SetValue") {
            continue;
        }
        const std::string deviceId = modelParameter(step, "DeviceId");
        if (!deviceId.empty() && modelParameter(step, "State") == "Input") {
            activity.inputs.emplace_back(deviceId, modelParameter(step, "Value"));
        }
    }
}

/**
 * @brief Пересобирает производные поля устройства: питание и входы.
 *
 * `powerControlled` и `inputs` — следствие состояний файла (Power и Input), как их считает
 * разбор. После правки состояний на модели их нужно обновить так же.
 */
inline void syncDeviceFields(model::Device& device) {
    device.powerControlled = false;
    device.inputs.clear();
    for (const auto& state : device.states) {
        if (state.id == "Power") {
            device.powerControlled = true;
        } else if (state.id == "Input") {
            for (const auto& value : state.values) {
                device.inputs.push_back(value);
            }
        }
    }
}

/// Свойство устройства: меняется существующее, иначе добавляется — но только там, где блок
/// свойств у устройства был (как раньше писал XML).
inline void setModelProperty(model::Device& device, const std::string& name, const std::string& value) {
    if (device.properties.empty()) {
        return;
    }
    auto found = std::ranges::find(device.properties, name, &model::Property::first);
    if (found != device.properties.end()) {
        found->second = value;
    } else {
        device.properties.emplace_back(name, value);
    }
}

/// Шаг «отправить команду» (Press): параметры в порядке, который пишет писатель.
inline model::ActionStep sendCommandStep(const std::string& deviceId, const std::string& command) {
    model::ActionStep step;
    step.target = "Device";
    step.operation = "SendCommand";
    step.parameters = {{"DeviceId", deviceId}, {"Command", command}, {"Modifier", "Press"}};
    return step;
}

/// Шаг «переключить состояние» (SetValue): параметры в порядке, который пишет писатель.
inline model::ActionStep setValueStep(const std::string& deviceId, const std::string& state, const std::string& value) {
    model::ActionStep step;
    step.target = "Device";
    step.operation = "SetValue";
    step.parameters = {{"DeviceId", deviceId}, {"State", state}, {"Value", value}};
    return step;
}

/// «Выключить всё» выключает устройство: шаг SetValue Power/Off в каждой активности PowerOff; ManualPower — false.
inline void enablePowerOff(model::RemoteConfig& config, model::Device& device, const std::string& deviceId) {
    setModelProperty(device, "ManualPower", "false");
    for (auto& activity : config.activities) {
        if (!activity.isPowerOff()) {
            continue;
        }
        activity.steps.push_back(setValueStep(deviceId, "Power", "Off"));
    }
}

/// Хеш IrProto.bin в модели; писатель восстановит из него свойство ProtocolCacheHash и <Protocols><Hash>.
[[nodiscard]] inline Result<void> updateModelProtocolHash(model::RemoteConfig& config, const TableFile& irProto) {
    if (!irProto.present || !irProto.table) {
        return {};
    }
    auto file = formats::buildIrProto(*irProto.table);
    if (!file) {
        return std::unexpected(std::move(file.error()));
    }
    config.protocolsHash = formats::protocolHash(*file);
    return {};
}

/// Правка модели; при ошибке модель не меняется, XML-кэш остаётся прежним.
using ModelChange = std::function<Result<void>(model::RemoteConfig&)>;

/**
 * @brief Применяет правку к модели, не трогая XML напрямую.
 *
 * Новый код правит модель; старый (`mutate`) продолжает работать с деревом. После
 * успешной правки XML-кэш считается устаревшим и будет собран из модели.
 */
[[nodiscard]] Result<void> mutateModel(ConfigDocument::Impl& impl, const ModelChange& change);

/// Правка модели вместе с таблицами ИК-данных (IrProto.bin, SsIr.bin).
using ModelIrChange = std::function<Result<void>(model::RemoteConfig&, IrData&)>;

/**
 * @brief Применяет правку к копиям модели и таблиц; при ошибке обе остаются прежними.
 *
 * Нужна там, где новая команда требует записи в IrProto.bin или SsIr.bin, а ссылка на
 * неё — поле модели (добавление устройства из базы ИК-кодов).
 */
[[nodiscard]] Result<void> mutateModelWithIr(ConfigDocument::Impl& impl, const ModelIrChange& change);

/**
 * @brief Текущее содержимое файлов конфигурации для записи.
 *
 * ActionLists.xml приводится в соответствие с кнопками, хеш протоколов — с IrProto.bin.
 * Пустые irProto/ssIr — файла нет.
 */
[[nodiscard]] Result<ConfigDocument::Files> currentFiles(const ConfigDocument::Impl& impl);

/// Записывает файл через временный, чтобы при сбое не остался испорченный файл.
[[nodiscard]] Result<void> writeFileAtomic(const std::filesystem::path& file, std::string_view content);

/// Новый идентификатор из 8 цифр, не занятый ни устройством, ни активностью.
[[nodiscard]] std::string uniqueId(const model::RemoteConfig& config);

/// Имя, не совпадающее с именами устройств: «Имя», «Имя (2)», «Имя (3)»…
[[nodiscard]] std::string uniqueLabel(const model::RemoteConfig& config, const std::string& label);

/// Код ссылки на запись SsIr.bin: «0xFFFF» + номер (16 бит, младший байт первым) — «0xFFFF0300».
[[nodiscard]] std::string rawCode(std::size_t index);

/// Номер записи SsIr.bin из кода «0xFFFF…»; nullopt — не ссылка на сырой код.
[[nodiscard]] std::optional<std::size_t> rawIndex(std::string_view code);

/**
 * @brief Наибольший номер записи SsIr.bin, который можно выдать новой команде.
 *
 * В коде под номер отведено два байта, но на пульте проверен только третий байт
 * кода (0xFFFF<номер>00); как прошивка читает четвёртый, неизвестно. До 255
 * обе записи совпадают байт в байт, дальше — риск, поэтому новые коды ограничены
 * одним байтом (так же делает afterglow). Чтение существующих номеров не меняется.
 */
inline constexpr std::size_t kMaxRawIndex = 0xFF;

/**
 * @brief Наибольший номер записи IrProto.bin, который можно выдать новому протоколу.
 *
 * Номер пишется в <Protocol> и в первые два байта <Code> (младший, старший; ir::codeText()),
 * формат допускает до 0xFFFF. На пульте проверены только номера в один байт: читает ли
 * прошивка старший байт, неизвестно. Предел взят с запасом по аналогии с kMaxRawIndex,
 * а не подтверждён на пульте. На практике до него не доходит: одинаковые протоколы
 * хранятся один раз. Не поместившаяся команда записывается сигналом в SsIr.bin
 * (tryInternProtocol(), setProtocolCommand()). Чтение существующих номеров не меняется.
 */
inline constexpr std::size_t kMaxProtocolIndex = 0xFF;

/**
 * @brief Добавить запись протокола в IrProto.bin (такая уже есть — вернуть её номер).
 *
 * Если файла не было, создаётся пустая таблица.
 * @return Номер записи; ErrorCode::Format — таблица не читается, номер больше kMaxProtocolIndex
 *         или таблица не помещается в смещения. При ошибке запись может остаться в таблице:
 *         вызывающий отменяет всю правку (mutate).
 */
[[nodiscard]] Result<std::size_t> internProtocol(IrData& ir, const formats::Bytes& entry);

/// То же для сырого кода в SsIr.bin; предел номера — kMaxRawIndex.
[[nodiscard]] Result<std::size_t> internRawCode(IrData& ir, const formats::Bytes& entry);

/// Результат tryInternProtocol().
struct InternedProtocol {
    std::size_t index = 0; ///< Номер записи в IrProto.bin
    bool added = false;    ///< Запись новая (таблица изменилась, нужен новый хеш протоколов)
};

/**
 * @brief Добавить запись протокола, если она помещается; иначе таблица не меняется.
 *
 * Для команд, которые при неудаче записываются сигналом в SsIr.bin.
 * @return nullopt — таблица не читается или переполнена.
 */
[[nodiscard]] std::optional<InternedProtocol> tryInternProtocol(IrData& ir, const formats::Bytes& entry);

} // namespace detail

} // namespace harmony
