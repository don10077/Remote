/**
 * @file configCheckTest.cpp
 * @brief Тесты проверки конфигурации, автоматического исправления и сравнения конфигураций.
 *
 * Основа — конфигурация, собранная в коде (`configFixtures.h`), и таблицы, собранные в коде
 * (`formatFixtures.h`): проблемы вносятся правкой XML или через API, а ожидания следуют из
 * конструкции фикстуры (правило 19). Настоящий дамп пульта проверяет отдельный тест через
 * `dumpFiles.h`; без `dumps/` он пропускается.
 */

#include "configFixtures.h"
#include "dumpFiles.h"
#include "formatFixtures.h"

#include "harmony/core/configDiff.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/ir/irEncode.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

using namespace harmony;

namespace {

using harmony::test::kActivityId;
using harmony::test::kConfigXml;
using harmony::test::kDvdActivityId;
using harmony::test::kPlayerId;
using harmony::test::kReceiverId;
using harmony::test::kTvId;

using harmony::test::replaceIn;
using harmony::test::withHash;

/// Документ из фикстуры с таблицами из кода.
ConfigDocument open(const std::string& xml) {
    return harmony::test::openFixture(xml);
}

/// Документ без ИК-таблиц — только XML.
ConfigDocument openWithoutTables(const std::string& xml) {
    return harmony::test::openFixture(xml, false);
}

std::size_t errors(const std::vector<Problem>& problems) {
    return countProblems(problems, Problem::Severity::Error);
}

/// Есть проблема с таким шаблоном текста.
bool has(const std::vector<Problem>& problems, const std::string& format) {
    return std::ranges::any_of(problems, [&](const Problem& p) { return p.what.format == format; });
}

const Problem* problem(const std::vector<Problem>& problems, Problem::Fix fix) {
    const auto it = std::ranges::find_if(problems, [fix](const Problem& p) { return p.fix == fix; });
    return it != problems.end() ? &*it : nullptr;
}

/// Конфигурация из @p count устройств, целевая модель — @p model.
std::string devicesXml(const std::string& model, int count) {
    std::string xml = "<Root><Properties><Property name=\"HarmonyTargetRemote\">" + model +
                      "</Property></Properties>";
    for (int i = 0; i < count; ++i) {
        xml += "<Device><Id>" + std::to_string(i) + "</Id><Type>Television</Type></Device>";
    }
    return xml + "</Root>";
}

/// Одно устройство с @p commands командами, целевая модель — @p model.
std::string deviceWithCommandsXml(const std::string& model, int commands) {
    std::string xml = "<Root><Properties><Property name=\"HarmonyTargetRemote\">" + model +
                      "</Property></Properties>";
    xml += "<Device><Id>100</Id><Type>Receiver</Type><Manufacturer>Denon</Manufacturer>"
           "<Model>AVR-X4000</Model><Presentation><Label>Ресивер</Label></Presentation><Commands>";
    for (int i = 0; i < commands; ++i) {
        xml += "<Command><Name>Cmd" + std::to_string(i) + "</Name>"
               "<Data><Protocol>4</Protocol><Code>0x0400F40101</Code></Data></Command>";
    }
    return xml + "</Commands></Device></Root>";
}

/// Места экранных кнопок активности.
std::vector<int> softPositions(const ConfigDocument& document, const std::string& activity) {
    std::vector<int> out;
    for (const auto& group : document.model().findActivity(activity)->controlGroups) {
        if (group.name != "HardButtons") {
            for (const auto& button : group.buttons) {
                out.push_back(button.position);
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace

TEST(ConfigCheck, CodeBuiltConfigurationHasNoProblems) {
    const auto problems = open(kConfigXml).check();
    EXPECT_TRUE(problems.empty()) << "фикстура собрана без проблем";
}

TEST(ConfigCheck, MissingIrTablesAreErrorsAndBlockRemotePackage) {
    const auto broken = ConfigDocument::fromXml(kConfigXml, "missing tables");
    ASSERT_TRUE(broken);
    EXPECT_GT(errors(broken->check()), 0U);
    EXPECT_FALSE(broken->toEzHex(true));
    EXPECT_TRUE(broken->toEzHex(false)); // испорченный документ можно хотя бы сохранить
}

TEST(ConfigCheck, RecoveryRefusesBackupWithDifferentHash) {
    const auto donor = open(kConfigXml);
    auto broken = ConfigDocument::fromXml(kConfigXml, "different hash");
    ASSERT_TRUE(broken);
    EXPECT_FALSE(broken->recoverIrTables(donor));
    EXPECT_EQ(broken->recoverIrTables(donor).error().message,
              "the backup protocol table has a different hash");
}

TEST(ConfigCheck, RecoveryFromCompatibleBackupAndUndo) {
    const auto hash = formats::protocolHash(harmony::test::codeTables().irProto);
    const auto donor = open(withHash(kConfigXml, hash));
    auto broken = openWithoutTables(withHash(kConfigXml, hash));
    EXPECT_GT(errors(broken.check()), 0U) << "без таблиц — ошибка";

    const auto snapshot = broken.snapshot();
    const auto recovered = broken.recoverIrTables(donor);
    ASSERT_TRUE(recovered) << recovered.error().message;
    EXPECT_EQ(errors(broken.check()), 0U);
    EXPECT_TRUE(broken.toEzHex(true));

    const auto package = broken.toEzHex(false);
    ASSERT_TRUE(package);
    const auto reopened = ConfigDocument::fromEzHex(*package, "reopened");
    ASSERT_TRUE(reopened);
    EXPECT_EQ(errors(reopened->check()), 0U);

    ASSERT_TRUE(broken.restore(snapshot));
    EXPECT_GT(errors(broken.check()), 0U) << "после отмены таблиц снова нет";
}

TEST(ConfigCheck, MissingCommandBreaksButtonsAndFixAllFreesThem) {
    // У ресивера пропала команда Mute — клавиша VolumeMute шлёт её и не сработает.
    auto document = open(replaceIn(kConfigXml, "Device", kReceiverId, "<Name>Mute</Name>",
                                   "<Name>MuteX</Name>"));
    const auto problems = document.check();
    const auto* broken = problem(problems, Problem::Fix::FreeHardKey);
    ASSERT_NE(broken, nullptr);
    EXPECT_EQ(broken->hardKey, "VolumeMute");
    EXPECT_EQ(broken->severity, Problem::Severity::Error);

    const auto fixed = document.fixAll();
    ASSERT_TRUE(fixed) << fixed.error().message;
    EXPECT_GT(*fixed, 0U);
    EXPECT_TRUE(document.check().empty());
}

TEST(ConfigCheck, SameActivityNamesAreRenamed) {
    auto document = open(kConfigXml);
    ASSERT_TRUE(document.setActivityLabel(kDvdActivityId, document.model().findActivity(kActivityId)->label));

    const auto problems = document.check();
    EXPECT_EQ(std::ranges::count_if(problems, [](const Problem& p) { return p.fix == Problem::Fix::Rename; }),
              2) << "две активности с одним именем";
    const auto rename = problem(problems, Problem::Fix::Rename);
    ASSERT_NE(rename, nullptr);
    ASSERT_TRUE(document.fixProblem(*rename));
    EXPECT_FALSE(has(document.check(), "another activity has the same name"));
    EXPECT_NE(document.model().findActivity(kActivityId)->label,
             document.model().findActivity(kDvdActivityId)->label);
}

TEST(ConfigCheck, IncompletePowerMapIsCompleted) {
    // Активность выключает плеер, но про ресивер ничего не говорит.
    auto document = open(replaceIn(kConfigXml, "Activity", kActivityId, "<On>200</On>", ""));
    const auto problems = document.check();
    const auto* power = problem(problems, Problem::Fix::CompletePowerMap);
    ASSERT_NE(power, nullptr);
    EXPECT_EQ(power->id, kActivityId);
    ASSERT_TRUE(document.fixProblem(*power));
    EXPECT_FALSE(has(document.check(), "not set whether these devices are on or off: %1"));
}

TEST(ConfigCheck, DeletedDeviceReferencesAreRemoved) {
    auto document = open(replaceIn(kConfigXml, "Activity", kActivityId, "<On>100</On>",
                                   "<On>100</On><On>11111111</On>"));
    const auto problems = document.check();
    const auto* deleted = problem(problems, Problem::Fix::RemoveDeleted);
    ASSERT_NE(deleted, nullptr);
    EXPECT_EQ(deleted->what.format, "switches on a device that was deleted");
    ASSERT_TRUE(document.fixAll());
    EXPECT_FALSE(has(document.check(), "switches on a device that was deleted"));
    EXPECT_EQ(errors(document.check()), 0U);
}

TEST(ConfigCheck, StateWithBothActionKindsIsReported) {
    // Питание телевизора — переключателем; добавляем ещё и прямые «вкл»/«выкл».
    auto document = open(replaceIn(kConfigXml, "Device", kTvId, "<RelativeActions/>",
                                   "<RelativeActions/><DiscreteActions/>"));
    const auto problems = document.check();
    EXPECT_TRUE(has(problems, "the state has both step-by-step and direct actions: the remote uses only "
                              "the step-by-step ones, direct selection is ignored"));
    EXPECT_EQ(errors(problems), 0U) << "это предупреждение";
}

TEST(ConfigCheck, BrokenSoftButtonIsRemoved) {
    // Кнопка активности шлётAspect, которой больше нет.
    auto document = open(replaceIn(kConfigXml, "Device", kTvId, "<Name>Aspect</Name>", "<Name>AspectX</Name>"));
    const auto problems = document.check();
    const auto* broken = problem(problems, Problem::Fix::RemoveSoftButton);
    ASSERT_NE(broken, nullptr);
    EXPECT_EQ(broken->id, kActivityId);
    EXPECT_EQ(broken->softPosition, 2);

    const auto copy = *broken;
    ASSERT_TRUE(document.fixProblem(copy));
    EXPECT_EQ(softPositions(document, kActivityId), (std::vector<int>{1, 4}));
    EXPECT_EQ(document.fixProblem(copy).error().code, ErrorCode::NotFound); // уже исправлено
}

TEST(ConfigCheck, LastButtonOnAPageLeavesNoPage) {
    // У ресивера одна экранная кнопка; команда переименована — кнопка битая и уходит вместе
    // со страницей, где больше нечего показывать.
    auto document = open(replaceIn(kConfigXml, "Device", kReceiverId, "<Name>VolumeUp</Name>",
                                   "<Name>VolumeUpX</Name>"));
    const auto problems = document.check();
    const auto* broken = problem(problems, Problem::Fix::RemoveSoftButton);
    ASSERT_NE(broken, nullptr);
    EXPECT_EQ(broken->id, kReceiverId);

    const auto fixed = document.fixProblem(*broken);
    ASSERT_TRUE(fixed) << fixed.error().message;
    const auto* device = document.model().findDevice(kReceiverId);
    ASSERT_NE(device, nullptr);
    ASSERT_EQ(device->controlGroups.size(), 1U);
    EXPECT_EQ(device->controlGroups.front().name, "HardButtons");
}

TEST(ConfigCheck, SecondSoftButtonOnOnePlaceIsMoved) {
    // Кнопка с места 2 — на место 1, где уже есть кнопка.
    auto document = open(replaceIn(kConfigXml, "Activity", kActivityId, "<Position>2</Position>",
                                   "<Position>1</Position>"));
    const auto problems = document.check();
    const auto* twice = problem(problems, Problem::Fix::MoveSoftButton);
    ASSERT_NE(twice, nullptr);
    EXPECT_EQ(twice->what.format, "two screen buttons at place %1, only one is shown");

    const auto copy = *twice;
    ASSERT_TRUE(document.fixProblem(copy));
    // Первое свободное место — 0 (места кнопок считаются от нуля).
    EXPECT_EQ(softPositions(document, kActivityId), (std::vector<int>{0, 1, 4}));
    EXPECT_EQ(document.fixProblem(copy).error().code, ErrorCode::NotFound);
}

TEST(ConfigCheck, BrokenStartStepsAreRemoved) {
    // Шаг запуска шлёт телевизору Home, которой больше нет.
    auto document = open(replaceIn(kConfigXml, "Device", kTvId, "<Name>Home</Name>", "<Name>HomeX</Name>"));
    const auto problems = document.check();
    const auto* steps = problem(problems, Problem::Fix::RemoveBrokenSteps);
    ASSERT_NE(steps, nullptr);
    EXPECT_EQ(steps->id, kActivityId);

    const auto copy = *steps;
    ASSERT_TRUE(document.fixProblem(copy));
    EXPECT_EQ(document.fixProblem(copy).error().code, ErrorCode::NotFound);
    EXPECT_TRUE(document.check().empty());
    // Шаги выбора входа остались.
    EXPECT_EQ(document.model().findActivity(kActivityId)->inputs.size(), 1U);
}

TEST(ConfigCheck, RemovingTheInputStepRemovesTheInputItCameFrom) {
    // Единственный вход активности — производный от шага SetValue/Input; шаг обращён
    // к устройству, которого нет.
    auto document = open(replaceIn(kConfigXml, "Activity", kActivityId,
                                   "<Parameter name=\"DeviceId\">100</Parameter>",
                                   "<Parameter name=\"DeviceId\">12345</Parameter>"));
    const auto problems = document.check();
    const auto* broken = problem(problems, Problem::Fix::RemoveBrokenSteps);
    ASSERT_NE(broken, nullptr);
    EXPECT_EQ(errors(problems), 1U) << "ошибка на шаг, роли и питание не трогаем";

    ASSERT_TRUE(document.fixProblem(*broken));
    // Убран шаг — убран и вход, который из него получился.
    EXPECT_TRUE(document.model().findActivity(kActivityId)->inputs.empty());
    EXPECT_TRUE(document.check().empty());
}

TEST(ConfigCheck, UsedDeviceIsSwitchedOn) {
    // Кнопка активности шлёт плееру, а активность его выключает.
    auto document = open(replaceIn(kConfigXml, "Activity", kActivityId, "<ActionId>200_VolumeUp_Hold</ActionId>",
                                   "<ActionId>400_PowerToggle_Press</ActionId>"));
    const auto problems = document.check();
    const auto* power = problem(problems, Problem::Fix::PowerOnDevice);
    ASSERT_NE(power, nullptr);
    EXPECT_EQ(power->fixDevice, kPlayerId);
    ASSERT_TRUE(document.fixProblem(*power));

    const auto& on = document.model().findActivity(kActivityId)->powerOn;
    EXPECT_NE(std::ranges::find(on, std::string(kPlayerId)), on.end());
    EXPECT_EQ(problem(document.check(), Problem::Fix::PowerOnDevice), nullptr);
}

TEST(ConfigCheck, ManualOnlyProblemsAreNotFixed) {
    // Две команды с одним именем: какую оставить — решает пользователь.
    auto document = open(replaceIn(kConfigXml, "Device", kReceiverId, "<Name>Mute</Name>", "<Name>VolumeUp</Name>"));
    const auto problems = document.check();
    const auto twice = std::ranges::find_if(problems, [](const Problem& p) {
        return p.what.format == "two commands are called “%1”, buttons cannot tell them apart";
    });
    ASSERT_NE(twice, problems.end());
    EXPECT_FALSE(twice->fixable());
    EXPECT_EQ(document.fixProblem(*twice).error().code, ErrorCode::Unsupported);
}

TEST(ConfigCheck, SameDeviceNamesAreRenamed) {
    auto document = open(kConfigXml);
    ASSERT_TRUE(document.setDeviceLabel(kReceiverId, document.model().findDevice(kTvId)->displayName()));

    const auto problems = document.check();
    const auto rename = std::ranges::find_if(problems, [](const Problem& p) {
        return p.fix == Problem::Fix::Rename && p.where == Problem::Where::Device;
    });
    ASSERT_NE(rename, problems.end());
    EXPECT_EQ(rename->what.format, "another device has the same name");

    ASSERT_TRUE(document.fixProblem(*rename));
    EXPECT_FALSE(has(document.check(), "another device has the same name"));
    EXPECT_NE(document.model().findDevice(kTvId)->displayName(),
             document.model().findDevice(kReceiverId)->displayName());
}

TEST(ConfigCheck, RecordedToggleSignalIsReported) {
    auto document = open(kConfigXml);
    const auto signal = ir::encode("RC5", 0x05, 0x10);
    ASSERT_TRUE(signal) << signal.error().message;
    const auto learned = document.learnCommand(kTvId, "Rc5Test", *signal);
    ASSERT_TRUE(learned) << learned.error().message;

    const auto problems = document.check();
    const auto reported = std::ranges::find_if(problems, [](const Problem& p) {
        return p.what.format == "%1 is stored as a recorded signal: its toggle bit never changes, so the "
                                "device may take two presses in a row for one long press";
    });
    ASSERT_NE(reported, problems.end());
    EXPECT_EQ(reported->severity, Problem::Severity::Warning);
    EXPECT_EQ(reported->id, kTvId);
    ASSERT_EQ(reported->what.args.size(), 1U);
    EXPECT_EQ(reported->what.args[0], "RC5");
}

TEST(ConfigCheck, TargetRemoteSwitchPreservesCommandsAndArchiveIdentity) {
    auto document = open(kConfigXml);
    const auto snapshot = document.snapshot();
    const auto identity = document.identity();
    const std::string start = document.targetRemote();
    const auto original = document.commandDetails(kTvId, "PowerToggle");
    ASSERT_TRUE(original);

    // Модель, не проверенная на запись: пакет собрать нельзя, но сохранить можно.
    ASSERT_TRUE(document.setTargetRemote("665"));
    EXPECT_EQ(document.targetRemote(), "665");
    EXPECT_EQ(document.identity().skin, identity.skin);
    const auto after = document.commandDetails(kTvId, "PowerToggle");
    ASSERT_TRUE(after);
    EXPECT_EQ(after->rawData(), original->rawData());
    EXPECT_FALSE(document.toEzHex(true));

    const auto saved = document.toEzHex(false);
    ASSERT_TRUE(saved);
    const auto reopened = ConfigDocument::fromEzHex(*saved, "reopened");
    ASSERT_TRUE(reopened);
    EXPECT_EQ(reopened->targetRemote(), "665");

    ASSERT_TRUE(document.restore(snapshot));
    EXPECT_EQ(document.targetRemote(), start);
}

TEST(ConfigCheck, RealDumpConfigurationHasNoProblems) {
    const auto dump = harmony::test::dumpFile("EZHex/harmony900", "*.EZHex");
    if (dump.empty()) GTEST_SKIP() << "dumps/EZHex/harmony900 нет — только на машине владельца";

    const auto archive = harmony::test::archiveOf(dump);
    const std::string xml = harmony::test::entryText(archive, "userconfig/UserConfiguration.xml");
    const auto tables = harmony::test::entryData(archive, "userconfig/IrProto.bin");
    if (xml.empty() || tables.empty()) GTEST_SKIP() << "в дампе нет UserConfiguration.xml или IrProto.bin";

    ConfigDocument::Files files;
    files.userConfiguration = xml;
    files.irProto = tables;
    files.ssIr = harmony::test::entryData(archive, "userconfig/SsIr.bin");

    const auto document = ConfigDocument::fromFiles(files, "dump");
    ASSERT_TRUE(document) << document.error().message;
    EXPECT_EQ(errors(document->check()), 0U);
}

TEST(ConfigDiff, SameConfigurationHasNoChanges) {
    EXPECT_TRUE(compareConfigurations(open(kConfigXml), open(kConfigXml)).empty());
}

TEST(ConfigDiff, ShowsRenamedDeviceAndRemovedActivity) {
    const auto before = open(kConfigXml);
    auto after = open(kConfigXml);
    ASSERT_TRUE(after.setDeviceLabel(kTvId, "Kitchen TV"));
    const std::string removed = after.model().findActivity(kDvdActivityId)->label;
    ASSERT_TRUE(after.removeActivity(kDvdActivityId));

    const auto changes = compareConfigurations(before, after);
    // Сначала устройства, затем активности; переименованное устройство видно и в
    // активности, которая его включает.
    ASSERT_EQ(changes.size(), 3U);
    EXPECT_EQ(changes[0].area, ConfigChange::Area::Device);
    EXPECT_EQ(changes[0].kind, ConfigChange::Kind::Changed);
    EXPECT_EQ(changes[0].item, "Kitchen TV");
    ASSERT_EQ(changes[0].details.size(), 1U);
    EXPECT_EQ(changes[0].details[0].format, "name: %1 → %2");

    EXPECT_EQ(changes[1].area, ConfigChange::Area::Activity);
    EXPECT_EQ(changes[1].kind, ConfigChange::Kind::Changed);
    EXPECT_EQ(changes[1].item, "Смотреть ТВ");
    ASSERT_EQ(changes[1].details.size(), 1U);
    EXPECT_EQ(changes[1].details[0].format, "switches on: %1 → %2");

    EXPECT_EQ(changes[2].area, ConfigChange::Area::Activity);
    EXPECT_EQ(changes[2].kind, ConfigChange::Kind::Removed);
    EXPECT_EQ(changes[2].item, removed);
    EXPECT_TRUE(changes[2].details.empty());
}

TEST(ConfigDiff, ListsCommandChangesWithCount) {
    const auto before = open(kConfigXml);
    const auto after = open(replaceIn(kConfigXml, "Device", kReceiverId, "<Name>Mute</Name>", "<Name>MuteX</Name>"));
    const auto changes = compareConfigurations(before, after);
    const auto receiver = std::ranges::find_if(changes,
                                               [](const ConfigChange& c) { return c.area == ConfigChange::Area::Device; });
    ASSERT_NE(receiver, changes.end());
    EXPECT_EQ(receiver->item, "Ресивер");
    ASSERT_EQ(receiver->details.size(), 2U);
    EXPECT_EQ(receiver->details[0].format, "new commands: %1");
    EXPECT_EQ(receiver->details[0].args[0], "MuteX");
    EXPECT_EQ(receiver->details[1].format, "commands removed: %1");
    EXPECT_EQ(receiver->details[1].args[0], "Mute");
}

// Число устройств — своё у каждой модели, и строка каталога называет источник (решение
// владельца 27.11). Фикстура — 13 устройств; модель 720 — 12 по таблице Logitech.
TEST(ConfigCheck, DeviceLimitComesFromTheCatalogModel) {
    const auto opened = ConfigDocument::fromXml(devicesXml("720", 13), "check");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto problems = opened->check();
    const auto reported = std::ranges::find_if(problems, [](const Problem& p) {
        return p.what.format == "%1 devices, the remote supports %2";
    });
    ASSERT_NE(reported, problems.end()) << "модель 720 — 12 устройств, фикстура — 13";
    EXPECT_EQ(reported->severity, Problem::Severity::Error);
    EXPECT_EQ(reported->what.args, (std::vector<std::string>{"13", "12"}));
}

// Числа нет — проверки нет: программа не подставляет общее число там, где источника нет.
// Фикстура — 16 устройств, чтобы красное было по поведению, а не по числу фикстуры.
TEST(ConfigCheck, ModelWithoutADeviceNumberIsNotChecked) {
    const auto opened = ConfigDocument::fromXml(devicesXml("harman-kardon-tc-30", 16), "check");
    ASSERT_TRUE(opened) << opened.error().message;
    const auto problems = opened->check();
    const auto reported = std::ranges::find_if(problems, [](const Problem& p) {
        return p.what.format == "%1 devices, the remote supports %2";
    });
    EXPECT_EQ(reported, problems.end()) << "у строки каталога числа нет: проверять нечем";
}

// Предел команд на устройство берётся из строки каталога целевой модели (замер 06.12 на 1100:
// press-индекс 172 играет / 174 молчит ≈ 87 команд). Источник «measured on remote» — предупреждение
// говорит «работать не будут»; «not verified on this model» — «не проверен». Модель без числа
// (900) не проверяется.
TEST(ConfigCheck, CommandLimitComesFromTheCatalogModel) {
    // 1100 — замерено: 88 команд → «работать не будут».
    const auto measured = ConfigDocument::fromXml(deviceWithCommandsXml("1100", 88), "check");
    ASSERT_TRUE(measured) << measured.error().message;
    const auto measuredProblems = measured->check();
    const auto reported = std::ranges::find_if(measuredProblems, [](const Problem& p) {
        return p.what.format ==
               "%1 commands, the remote plays only the first %2, the rest will not work";
    });
    ASSERT_NE(reported, measuredProblems.end()) << "1100 — предел 87, фикстура 88 команд";
    EXPECT_EQ(reported->severity, Problem::Severity::Warning);
    EXPECT_EQ(reported->what.args, (std::vector<std::string>{"88", "87"}));

    // 87 команд — ровно предел, предупреждения нет.
    const auto atLimit = ConfigDocument::fromXml(deviceWithCommandsXml("1100", 87), "check");
    ASSERT_TRUE(atLimit) << atLimit.error().message;
    EXPECT_FALSE(has(atLimit->check(),
                     "%1 commands, the remote plays only the first %2, the rest will not work"));

    // 1000 — не проверено: предупреждение говорит «не проверен».
    const auto unverified = ConfigDocument::fromXml(deviceWithCommandsXml("1000", 88), "check");
    ASSERT_TRUE(unverified) << unverified.error().message;
    const auto unverifiedProblems = unverified->check();
    const auto reportedUn = std::ranges::find_if(unverifiedProblems, [](const Problem& p) {
        return p.what.format == "%1 commands, the remote may play only the first %2 — the limit is "
                                "not verified for this model, the rest may not work";
    });
    ASSERT_NE(reportedUn, unverifiedProblems.end()) << "1000 — предел не проверен, предупреждение должно это говорить";
    EXPECT_EQ(reportedUn->severity, Problem::Severity::Warning);

    // 900 — предела команд нет: проверки нет.
    const auto noLimit = ConfigDocument::fromXml(deviceWithCommandsXml("900", 200), "check");
    ASSERT_TRUE(noLimit) << noLimit.error().message;
    const auto noLimitProblems = noLimit->check();
    EXPECT_FALSE(has(noLimitProblems,
                     "%1 commands, the remote plays only the first %2, the rest will not work"));
    EXPECT_FALSE(
        has(noLimitProblems,
            "%1 commands, the remote may play only the first %2 — the limit is not verified for this "
            "model, the rest may not work"));
}

// Страницы активности проверяются по схеме целевого семейства: 1100 включает каждую
// страницу своим свойством (замер 30.11 по реальному config), поэтому страница с кнопками
// без этого свойства остаётся пустой. 900 обходится двумя общими флагами, и постраничных
// свойств у неё нет.
TEST(ConfigCheck, PageWithoutItsPropertyShowsNothingOnPerGroupModels) {
    auto activityXml = [](const std::string& model, const std::string& properties) {
        return "<Root><Properties><Property name=\"HarmonyTargetRemote\">" + model +
               "</Property></Properties><Activity><Id>300</Id><Type>VirtualTelevisionN</Type>"
               "<Properties>" + properties + "</Properties>"
               "<Presentation><Label>Смотреть ТВ</Label><ControlGroup name=\"Transport\">"
               "<Button name=\"Play\"><Label></Label><ActionId>100_Play_Press</ActionId></Button>"
               "</ControlGroup></Presentation></Activity></Root>";
    };

    const auto perGroup = openWithoutTables(activityXml("1100", "")).check();
    const auto reported = std::ranges::find_if(perGroup, [](const Problem& p) {
        return p.what.format == "page %1 has buttons, but no property enables it: "
                                "the remote shows an empty page";
    });
    ASSERT_NE(reported, perGroup.end()) << "для 1100 страница без свойства не показывается";
    EXPECT_EQ(reported->severity, Problem::Severity::Warning);
    EXPECT_EQ(reported->what.args, (std::vector<std::string>{"Transport"}));

    const auto enabled = openWithoutTables(
        activityXml("1100", "<Property name=\"ControlGroup_Transport\">True</Property>")).check();
    EXPECT_FALSE(has(enabled, "page %1 has buttons, but no property enables it: "
                              "the remote shows an empty page"))
        << "страница со своим свойством — не проблема";

    const auto generic = openWithoutTables(
        activityXml("900", "<Property name=\"ControlGroup_Soft Buttons\">True</Property>")).check();
    EXPECT_FALSE(has(generic, "page %1 has buttons, but no property enables it: "
                              "the remote shows an empty page"))
        << "900 включает страницы общим флагом";
}

// Клетка экрана 1100 показывает текст (замер по настоящему config: 195 кнопок с позицией,
// у всех текст, значков нет). Если текста нет, показать нечего — программа сообщает об этом,
// а не придумывает подпись. 900 показывает в клетке значок, поэтому там это не проблема.
TEST(ConfigCheck, CellWithoutTextShowsNothingOnTextCellModels) {
    const auto cellXml = [](const std::string& model) {
        return "<Root><Properties><Property name=\"HarmonyTargetRemote\">" + model +
               "</Property></Properties><Activity><Id>300</Id><Type>VirtualTelevisionN</Type>"
               "<Presentation><Label>Смотреть ТВ</Label><ControlGroup name=\"Misc\">"
               "<Button><Label></Label><Icon>aspect</Icon><Position>1</Position><ActionId>"
               "100_Aspect_Press</ActionId></Button></ControlGroup></Presentation></Activity></Root>";
    };

    const auto textCells = openWithoutTables(cellXml("1100")).check();
    const auto reported = std::ranges::find_if(textCells, [](const Problem& p) {
        return p.what.format == "%1 shows text in screen cells: the button has no text to show";
    });
    ASSERT_NE(reported, textCells.end()) << "для 1100 клетка без текста не показывается";
    EXPECT_EQ(reported->severity, Problem::Severity::Warning);
    EXPECT_EQ(reported->what.args, (std::vector<std::string>{"1100"}));

    const auto iconCells = openWithoutTables(cellXml("900")).check();
    EXPECT_FALSE(has(iconCells, "%1 shows text in screen cells: the button has no text to show"))
        << "900 показывает в клетке значок";
}
