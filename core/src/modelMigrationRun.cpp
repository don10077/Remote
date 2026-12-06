/**
 * @file modelMigrationRun.cpp
 * @brief X5: служба ядра — читатель, X2, X4 и пакет цели в одном месте.
 *
 * Тесты — `tests/modelMigrationRunTest.cpp`.
 */

#include "harmony/core/modelMigrationRun.h"

#include "actionLists.h"
#include "configDocumentImpl.h"
#include "xmlDom.h"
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
#include <charconv>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

namespace harmony {
namespace {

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

/// Читает задержку из исходного XML, в пределах каталога настроек устройства.
int timingMs(std::string_view text) {
    int value = 0;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, value);
    return parsed.ec == std::errc{} && parsed.ptr == end && value >= 0 && value <= 10000 ? value : 0;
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
        int pressPreSilence = 0;
        int holdPreSilence = 0;
        for (const auto& [key, value] : source.properties(PropertyScope::DeviceTiming, device.id)) {
            if (key == "PressPreSilence") pressPreSilence = timingMs(value);
            if (key == "HoldPreSilence") holdPreSilence = timingMs(value);
        }

        for (const auto& command : device.commands) {
            SourceCommand fact;
            fact.name = command.name;
            fact.pressPreSilenceMs = pressPreSilence;
            fact.holdPreSilenceMs = holdPreSilence;

            // Родные записи уже содержат все варианты, паузы и повторы.
            // Декодирование первого кадра здесь потеряло бы исполняемое поведение.
            if (command.press) {
                auto press = source.commandSequence(device.id, command.name, false);
                if (!press) {
                    report.add(MigrationKind::Command, command.name, MigrationOutcome::Reported,
                               press.error().message, true);
                    facts.commands.push_back(std::move(fact));
                    continue;
                }
                fact.nativePress = std::move(*press);
                if (command.hold) {
                    auto hold = source.commandSequence(device.id, command.name, true);
                    if (!hold) {
                        report.add(MigrationKind::Command, command.name,
                                   MigrationOutcome::Reported, hold.error().message, true);
                    } else {
                        fact.nativeHold = std::move(*hold);
                    }
                }
                facts.commands.push_back(std::move(fact));
                continue;
            }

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

Result<void> checkMigrationTarget(std::string_view targetModel) {
    const ModelInfo target = modelInfo(targetModel);
    if (!target.known) {
        return makeError(ErrorCode::Unsupported, "the target model %1 is not in the catalog",
                         {std::string(targetModel)});
    }
    if (!hasUserXmlWriter(target.architecture)) {
        return makeError(ErrorCode::Unsupported,
                         "the target model %1 has no configuration writer for family %2",
                         {std::string(targetModel), std::to_string(target.architecture)});
    }
    return {};
}

Result<MigrationRun> runModelMigration(const MigrationInput& input) {
    if (auto target = checkMigrationTarget(input.targetModel); !target) {
        return std::unexpected(std::move(target.error()));
    }
    const ModelInfo target = modelInfo(input.targetModel);
    const bool protocolCode = irStorageOf(target.architecture) == IrStorage::ProtocolCode;
    const bool reverseSequences = protocolCode &&
        input.source.irStorage() == IrStorage::DeviceSequence;
    if (auto tables = input.source.checkIrData(); !tables) {
        return std::unexpected(std::move(tables.error()));
    }

    // Снимок нужен для родного пакета. Редактируемый проект создаётся без него.
    const bool project = input.baseEzHex.empty();
    if (!project) {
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
    }

    MigrationRun run;
    if (protocolCode && !reverseSequences) {
        for (const auto& device : input.source.model().devices) {
            for (const auto& command : device.commands) {
                const auto details = input.source.commandDetails(device.id, command.name);
                if (!details) return std::unexpected(details.error());
                if (details->signal.durations.empty())
                    return makeError(ErrorCode::Format, "the command produces an empty IR signal");
            }
        }
    }
    const auto facts = protocolCode && !reverseSequences ? std::vector<ReaderFacts>{}
                                    : readerFacts(input.source, run.migrated.report);

    // X2: каждая команда получает номер раскладки цели, а не номер источника.
    std::vector<MigratedDeviceCommands> mapped;
    for (std::size_t index = 0; index < input.source.model().devices.size(); ++index) {
        if (protocolCode) break;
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

        // Порядок таблицы — чередование: нажатие и удержание каждой команды подряд
        // (см. remapCommandReferences). Родной порядок «сначала все нажатия, затем
        // удержания» сажает hold большого устройства за предел проигрывания прошивки.
        run.table.devices.push_back({});
        for (auto& command : commands) {
            if (command.press) {
                run.table.devices.back().push_back(std::move(command.sequence));
            }
            if (command.hold) {
                run.table.devices.back().push_back(std::move(command.holdSequence));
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
    formats::IrTable reverseProtocols;
    if (reverseSequences) {
        for (std::size_t d = 0; d < run.migrated.target.devices.size(); ++d) {
            auto& device = run.migrated.target.devices[d];
            for (std::size_t c = 0; c < device.commands.size(); ++c) {
                auto& command = device.commands[c];
                const auto converted = protocolFromSequences(facts[d].commands[c]);
                if (!converted) {
                    run.migrated.report.add(MigrationKind::Command,
                        device.label + " / " + command.name, MigrationOutcome::Reported,
                        converted.error().message, true);
                    continue;
                }
                auto existing = std::ranges::find(reverseProtocols.entries, converted->protocol);
                if (existing == reverseProtocols.entries.end()) {
                    reverseProtocols.entries.push_back(converted->protocol);
                    existing = std::prev(reverseProtocols.entries.end());
                }
                const auto index = static_cast<unsigned>(existing - reverseProtocols.entries.begin());
                if (index > 255) {
                    return makeError(ErrorCode::Unsupported, "too many protocols for the target code table");
                }
                command.protocol = static_cast<int>(index);
                command.code = ir::codeText(converted->code, index);
                command.press.reset();
                command.hold.reset();
                command.native.clear();
                command.protocolName.clear();
                run.migrated.report.add(MigrationKind::Command,
                    device.label + " / " + command.name, MigrationOutcome::Converted,
                    "press, hold and toggle checked against the native protocol");
            }
        }
        if (run.migrated.report.blocksExport()) return run;
    }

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

    const auto originalFiles = input.source.documentFiles();
    if (!originalFiles) return std::unexpected(originalFiles.error());
    auto ssIr = protocolCode ? Result<formats::Bytes>(reverseSequences
                                ? formats::writeSsIr(formats::IrTable{}) : originalFiles->ssIr)
                            : formats::buildSsirSequences(run.table);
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

    if (project) {
        pugi::xml_document draft;
        if (auto loaded = detail::loadDom(draft, xml); !loaded) {
            return std::unexpected(std::move(loaded.error()));
        }
        detail::setProperty(draft.child("Root").child("Properties"),
                            detail::kMigrationDraftProperty, "true");
        xml = detail::saveDom(draft);
    }

    ConfigDocument::Files files;
    files.userConfiguration = std::move(xml);
    files.ssIr = std::move(*ssIr);
    if (protocolCode) {
        if (reverseSequences) {
            auto protocols = formats::buildIrProto(reverseProtocols);
            if (!protocols) return std::unexpected(protocols.error());
            files.irProto = std::move(*protocols);
            // У 1100 определения действий встроены в XML; у 900/1000 — отдельный файл.
            // Копируем также пользовательские макросы, а не только стандартные Press/Hold.
            pugi::xml_document sourceDom;
            if (auto loaded = detail::loadDom(sourceDom, originalFiles->userConfiguration); !loaded)
                return std::unexpected(loaded.error());
            pugi::xml_document actions;
            auto root = actions.append_child("Root");
            for (const auto& action : sourceDom.child("Root").children("ActionList"))
                root.append_copy(action);
            files.actionLists = detail::saveDom(actions);
            files.actionListsPresent = true;
        } else {
            files.irProto = originalFiles->irProto;
            files.actionLists = originalFiles->actionLists;
            files.actionListsPresent = originalFiles->actionListsPresent;
        }
    }
    auto document = ConfigDocument::fromFiles(files, input.targetModel);
    if (!document) {
        return std::unexpected(std::move(document.error()));
    }
    if (auto chosen = document->setTargetRemote(input.targetModel); !chosen) {
        return std::unexpected(std::move(chosen.error()));
    }
    if (run.migrated.report.blocksExport()) {
        run.problems = document->check();
        return run;
    }

    auto package = project ? document->toEzHex(false) : buildTargetPackage(input.baseEzHex, *document);
    if (!package) {
        return std::unexpected(std::move(package.error()));
    }
    const auto assembled = ConfigDocument::fromEzHex(*package, input.targetModel);
    if (!assembled) {
        return std::unexpected(assembled.error());
    }
    run.problems = assembled->check();
    if (run.ready()) run.package = std::move(*package);
    return run;
}

Result<MigrationRun> prepareRemoteExport(const MigrationInput& input) {
    if (auto supported = checkMigrationTarget(input.targetModel); !supported)
        return std::unexpected(supported.error());
    if (!input.baseEzHex.empty()) {
        const auto base = ConfigDocument::fromEzHex(input.baseEzHex, "target");
        if (!base) return std::unexpected(base.error());
        if (normalizedModelId(base->targetRemote()) != normalizedModelId(input.targetModel))
            return makeError(ErrorCode::Unsupported, "the package base is for another remote");
    }
    auto active = input.source.activeConfiguration();
    if (!active) return std::unexpected(active.error());
    // Команды сверх предела целевой модели в пакет не кладутся: на пульте они
    // молчат, а предпросмотр записи должен показывать то, что действительно уйдёт.
    if (auto trimmed = active->trimCommandsFor(input.targetModel); !trimmed)
        return std::unexpected(std::move(trimmed.error()));
    // При экспорте на исходную модель сохраняем её родные назначения и команды.
    if (input.targetModel == active->targetRemote()) {
        MigrationRun run;
        run.migrated.target = active->model();
        auto package = input.baseEzHex.empty() ? active->toEzHex(false)
            : buildTargetPackage(input.baseEzHex, *active);
        if (!package) return std::unexpected(package.error());
        const auto reopened = ConfigDocument::fromEzHex(*package, "export");
        if (!reopened) return std::unexpected(reopened.error());
        run.problems = reopened->check();
        if (run.ready()) run.package = std::move(*package);
        return run;
    }
    return runModelMigration({.source = *active, .targetModel = input.targetModel,
        .profileKeys = input.profileKeys, .deviceCells = input.deviceCells,
        .activityCells = input.activityCells, .baseEzHex = input.baseEzHex});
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
