/**
 * @file modelMigrationRun.cpp
 * @brief X5: служба ядра — читатель, X2, X4 и пакет цели в одном месте.
 *
 * Тесты — `tests/modelMigrationRunTest.cpp`.
 */

#include "harmony/core/modelMigrationRun.h"

#include "actionLists.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/ssirSequences.h"
#include "harmony/core/ir/carrierVm.h"
#include "harmony/core/ir/nativeProtocol.h"
#include "harmony/core/modelInfo.h"
#include "harmony/core/modelKeys.h"
#include "harmony/core/modelMigrationPackage.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/remoteFamily.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace harmony {
namespace {

/// Семейства, чью конфигурацию писатель собирает, подтверждены настоящими файлами:
/// 11 (файл 1100) и 15 (файл 900). У arch 14 в сохранённых дампах конфигурации нет —
/// только блок <INFORMATION>, поэтому писателя нет. Это решение программы, его
/// утверждает тест `ModelMigrationRun.RefusesFamilyWithoutWriter`.
bool familyHasWriter(int architecture) {
    return architecture == 11 || architecture == 15;
}

/// Имена ячеек экрана в том порядке, в каком их передал вызывающий (K4, A1):
/// служба не читает содержимое профилей и не знает порядка экранов цели.
std::vector<std::string> cellNames(std::span<const ScreenCell> devices,
                                   std::span<const ScreenCell> activities) {
    std::vector<std::string> names;
    for (const auto& cell : devices) {
        if (!cell.key.empty()) {
            names.push_back(cell.key);
        }
    }
    for (const auto& cell : activities) {
        if (!cell.key.empty()) {
            names.push_back(cell.key);
        }
    }
    return names;
}

/// Начинается ли сигнал с отдельного этапа нажатия: только тогда индекс слова внутри
/// сигнала можно назвать точкой повтора, а не предположить.
bool startsWith(const std::vector<std::uint16_t>& prefix, const std::vector<std::uint16_t>& full) {
    return prefix.size() < full.size() && std::equal(prefix.begin(), prefix.end(), full.begin());
}

} // namespace

bool MigrationRun::ready() const {
    if (migrated.report.blocksExport()) {
        return false;
    }
    return countProblems(problems, Problem::Severity::Error) == 0;
}

std::vector<ReaderFacts> readerFacts(const ConfigDocument& source, MigrationReport& report) {
    std::vector<ReaderFacts> out;
    for (const auto& device : source.model().devices) {
        ReaderFacts facts;
        facts.deviceId = device.id;

        for (const auto& command : device.commands) {
            SourceCommand fact;
            fact.name = command.name;

            const auto details = source.commandDetails(device.id, command.name);
            if (!details) {
                report.add(MigrationKind::Command, command.name, MigrationOutcome::Reported,
                           "the reader named no signal for command “" + command.name + "”: "
                               + details.error().message,
                           true);
                facts.commands.push_back(std::move(fact));
                continue;
            }
            fact.signal = details->signal;
            if (fact.signal.durations.empty()) {
                report.add(MigrationKind::Command, command.name, MigrationOutcome::Reported,
                           "the reader named no signal for command “" + command.name + "”", true);
                facts.commands.push_back(std::move(fact));
                continue;
            }

            // Общий повтор (27.11): слова назвал читатель в записи Device Sequence; служба
            // их не придумывает и передаёт X2 как есть — первый кадр для этого не подходит.
            if (details->deviceSequence) {
                const auto recorded = source.commandSequence(device.id, command.name, false);
                if (recorded && !recorded->variants.empty()) {
                    fact.sharedRepeatWords = recorded->variants.front().sharedRepeat;
                }
            }

            // Протокол называет читатель по всему сигналу, а не только по первому кадру.
            const auto protocol = ir::nativeProtocolOf(fact.signal);
            if (!protocol) {
                // Фактов нет: X2 перенесёт кадр как есть и скажет, что поведение может
                // отличаться. Программа бит не придумывает.
                facts.commands.push_back(std::move(fact));
                continue;
            }
            fact.protocol = protocol->protocol;

            const auto program = ir::nativeCommand(protocol->protocol, protocol->address,
                                                   protocol->command);
            if (!program) {
                report.add(MigrationKind::Command, command.name, MigrationOutcome::Reported,
                           "the program of protocol “" + protocol->protocol + "” is not known for "
                               + "command “" + command.name + "”: the repeat point and the toggle "
                               + "bit cannot be named",
                           true);
                facts.commands.push_back(std::move(fact));
                continue;
            }

            // Точка повтора — из данных программы протокола: отдельный этап повтора и
            // нажатие, которое начинается тем же кадром.
            const auto press = ir::runCarrier(program->protocol, program->code, 0, 0);
            const auto held = ir::runCarrier(program->protocol, program->code, 0, 1);
            if (press && held && held->stages.size() > press->stages.size()
                && !press->stageWords.empty() && !press->stageDurations.empty()) {
                const ir::IrSignal stage{fact.signal.frequency, press->stageDurations.front()};
                const auto pressWords = formats::variantFromSignal(stage).words;
                if (startsWith(pressWords, formats::variantFromSignal(fact.signal).words)) {
                    fact.repeatAt = pressWords.size();
                }
            }

            // Бит переключения: вторая «фотография» только когда программа знает позицию бита.
            if (press) {
                const auto flipped = ir::runCarrier(program->protocol, program->code, 1, 0);
                if (flipped && flipped->signal != press->signal) {
                    fact.toggleVariant = flipped->signal;
                }
            }

            facts.commands.push_back(std::move(fact));
        }

        out.push_back(std::move(facts));
    }
    return out;
}

Result<MigrationRun> runModelMigration(const MigrationInput& input) {
    const ModelInfo target = modelInfo(input.targetModel);
    if (!target.known) {
        return makeError(ErrorCode::Unsupported, "the target model %1 is not in the catalog",
                         {input.targetModel});
    }
    if (!familyHasWriter(target.architecture)) {
        return makeError(ErrorCode::Unsupported,
                         "the target model %1 has no configuration writer for family %2",
                         {input.targetModel, std::to_string(target.architecture)});
    }
    if (auto tables = input.source.checkIrData(); !tables) {
        return std::unexpected(std::move(tables.error()));
    }

    // Основа обязана быть чтением того же пульта, на который записывают (владелец 27.11).
    const auto base = formats::parseEzHex(input.baseEzHex);
    if (!base) {
        return std::unexpected(std::move(base.error()));
    }
    const RemoteModel* baseModel = catalogModelBySkin(base->identity.skin);
    if (baseModel == nullptr) {
        return makeError(ErrorCode::Unsupported,
                         "the package base names no catalog model (skin %1): a snapshot of the "
                         "target remote is required",
                         {std::to_string(base->identity.skin)});
    }
    if (normalizedModelId(baseModel->id) != normalizedModelId(input.targetModel)) {
        return makeError(ErrorCode::Unsupported,
                         "the base snapshot names model %1, not the target model %2: the base must "
                         "be a read of the remote being written",
                         {std::string(baseModel->id), input.targetModel});
    }

    MigrationRun run;
    const auto facts = readerFacts(input.source, run.migrated.report);

    // X2: каждая команда получает номер раскладки цели, а не номер источника.
    std::vector<MigratedDeviceCommands> mapped;
    for (std::size_t index = 0; index < input.source.model().devices.size(); ++index) {
        const auto& device = input.source.model().devices[index];
        const ReaderFacts* entry = nullptr;
        for (const auto& item : facts) {
            if (item.deviceId == device.id) {
                entry = &item;
                break;
            }
        }
        auto commands = mapIrCommands(entry->commands);
        remapCommandReferences(commands, static_cast<int>(index), 0);

        // Таблица цели в том же порядке: команда без последовательности номера не получает.
        run.table.devices.push_back({});
        for (const auto& command : commands) {
            if (!command.sequence.variants.empty()) {
                run.table.devices.back().push_back(command.sequence);
            }
        }
        mapped.push_back(MigratedDeviceCommands{device.id, std::move(commands)});
    }

    const auto names = cellNames(input.deviceCells, input.activityCells);
    const auto keys = modelKeys(target, input.profileKeys, names, &input.source.model());
    const auto migrated = migrateModel(input.source.model(), target, keys, input.deviceCells,
                                       input.activityCells, mapped);

    // Отчёт читателя идёт первым: служба сообщает о фактах, которые назвал читатель,
    // и не даёт переносу их затереть.
    run.migrated.target = std::move(migrated.target);
    for (const auto& item : migrated.report.items) {
        run.migrated.report.add(item.kind, item.name, item.outcome, item.reason, item.blocks);
    }

    // Предупреждения X2, которые не блокируют перенос, тоже должны быть в отчёте.
    for (const auto& device : mapped) {
        for (const auto& command : device.commands) {
            if (!command.warnings.empty()) {
                run.migrated.report.add(MigrationKind::Command, command.name,
                                        MigrationOutcome::Converted, command.warning());
            }
        }
    }

    auto ssIr = formats::buildSsirSequences(run.table);
    if (!ssIr) {
        return std::unexpected(std::move(ssIr.error()));
    }

    std::string xml = migratedModelXml(run.migrated, target);
    if (actionStorageOf(target.architecture) == ActionStorage::EmbeddedInUserConfiguration) {
        auto synced = detail::syncEmbeddedActionLists(xml, run.migrated.target);
        if (!synced) {
            return std::unexpected(std::move(synced.error()));
        }
        xml = std::move(*synced);
    }

    ConfigDocument::Files files;
    files.userConfiguration = xml;
    files.ssIr = std::move(*ssIr);
    auto document = ConfigDocument::fromFiles(files, input.targetModel);
    if (!document) {
        return std::unexpected(std::move(document.error()));
    }
    if (auto chosen = document->setTargetRemote(input.targetModel); !chosen) {
        return std::unexpected(std::move(chosen.error()));
    }
    run.problems = document->check();

    // Файл с потерями не собирается как готовый: вызывающий показывает отчёт и решает.
    if (!run.ready()) {
        return run;
    }

    auto package = buildTargetPackage(input.baseEzHex, *document);
    if (!package) {
        return std::unexpected(std::move(package.error()));
    }
    run.package = std::move(*package);
    return run;
}

Result<MigrationApply> applyMigration(const ConfigDocument& source, const MigrationRun& run) {
    if (!run.ready()) {
        const auto blockers = run.migrated.report.reported();
        return makeError(ErrorCode::Unsupported, "the migrated file is not ready to write: %1",
                         {blockers.empty() ? std::string("the check found errors")
                                           : blockers.front().name});
    }

    auto target = ConfigDocument::fromEzHex(run.package, "migrated");
    if (!target) {
        return std::unexpected(std::move(target.error()));
    }
    auto own = source.toEzHex(false);
    if (!own) {
        return std::unexpected(std::move(own.error()));
    }

    MigrationApply applied{std::move(*target), source.targetRemote(), std::move(*own)};
    return applied;
}

Result<ConfigDocument> undoMigration(const MigrationApply& applied) {
    auto document = ConfigDocument::fromEzHex(applied.originalPackage, "original");
    if (!document) {
        return std::unexpected(std::move(document.error()));
    }
    if (!applied.originalModel.empty()) {
        if (auto chosen = document->setTargetRemote(applied.originalModel); !chosen) {
            return std::unexpected(std::move(chosen.error()));
        }
    }
    return document;
}

} // namespace harmony
