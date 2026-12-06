/**
 * @file migrationCommands.cpp
 * @brief Команда `migrate`: перенос конфигурации на целевую модель и пакет цели.
 *
 * Решения переноса принимает ядро (`harmony::runModelMigration`), здесь только аргументы,
 * печать отчёта и запись. Файл не готов к записе, если отчёт назвал потери или проверка
 * нашла ошибки: команда возвращает 3 и ничего не пишет.
 *
 * Единичные тесты на эту команду нет: она тонкая обёртка над ядром, решения ядра
 * утверждают тесты `tests/modelMigrationRunTest.cpp`. Проверяется здесь — только аргументы
 * и порядок шагов (отчёт до записи, `--yes` обязателен, свежий бэкап делает `runWrite`).
 */

#include "migrationCommands.h"

#include "cliCommon.h"
#include "cliFiles.h"
#include "remoteCommands.h"

#include "harmony/core/modelMigrationRun.h"
#include "harmony/core/profileKeys.h"

#include <fstream>
#include <iostream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace harmony::cli {
namespace {

/// Пути argv уже переведены в UTF-8 главным модулем CLI.
std::filesystem::path path(const char* text) {
    return std::filesystem::path(reinterpret_cast<const char8_t*>(text));
}

std::string readTextFile(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::vector<std::uint8_t> readBytes(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

const char* kindText(harmony::MigrationKind kind) {
    switch (kind) {
        case harmony::MigrationKind::Device:   return "device";
        case harmony::MigrationKind::Activity: return "activity";
        case harmony::MigrationKind::Command:  return "command";
        case harmony::MigrationKind::Button:   return "button";
        case harmony::MigrationKind::Icon:     return "icon";
    }
    return "item";
}

const char* outcomeText(harmony::MigrationOutcome outcome) {
    switch (outcome) {
        case harmony::MigrationOutcome::Carried:   return "carried";
        case harmony::MigrationOutcome::Converted: return "converted";
        case harmony::MigrationOutcome::Reported:  return "not carried";
    }
    return "item";
}

/// Отчёт переноса: каждое имя с причиной. Ничего не убирается молча.
void printReport(const harmony::MigrationReport& report) {
    std::cout << "Migration report:\n";
    if (report.items.empty()) {
        std::cout << "  nothing to say: every item was carried\n";
        return;
    }
    for (const auto& item : report.items) {
        std::cout << "  " << kindText(item.kind) << " " << item.name << ": "
                  << outcomeText(item.outcome) << " - " << item.reason;
        if (item.blocks) {
            std::cout << " [blocks writing]";
        }
        std::cout << "\n";
    }
}

} // namespace

int runMigrationCommand(std::span<char*> args, const std::string& host) {
    if (args.size() < 4) {
        std::cerr << "Usage: harmony-cli migrate <source config> <target model> "
                     "--base <snapshot of the target remote> [--profile <profile.json>] "
                     "[--out <file.EZHex>] [--yes] [--experimental] "
                     "[--no-backup [<point of return>]]\n";
        return 1;
    }

    const std::string targetModel = args[3];
    std::filesystem::path base;
    std::filesystem::path profileFile;
    std::filesystem::path out;
    bool yes = false;
    bool experimental = false;
    bool noBackup = false;
    std::filesystem::path returnPoint;
    for (std::size_t i = 4; i < args.size(); ++i) {
        const std::string_view option(args[i]);
        if (option == "--base" && i + 1 < args.size()) {
            base = path(args[++i]);
        } else if (option == "--profile" && i + 1 < args.size()) {
            profileFile = path(args[++i]);
        } else if (option == "--out" && i + 1 < args.size()) {
            out = path(args[++i]);
        } else if (option == "--no-backup") {
            // При экспериментальном прогоне точка возврата не нужна: во время проверки
            // конфигурация пульта заведомо не рабочая.
            noBackup = true;
            // Необязательное значение: следующий ключ (`--yes`, `--experimental`) — не путь.
            if (i + 1 < args.size() && !std::string_view(args[i + 1]).starts_with("--")) {
                returnPoint = path(args[++i]);
            }
        } else if (option == "--yes") {
            yes = true;
        } else if (option == "--experimental") {
            experimental = true;
        } else {
            std::cerr << "Unknown option: " << option << "\n";
            return 1;
        }
    }

    // Основа — снимок того пульта, на который записывают. CLI не решает сам, какой снимок
    // брать: его даёт владелец командой `harmony-cli backup` (чтение целевого пульта).
    if (base.empty()) {
        std::cerr << "The package base must be a read of the target remote: --base <file.EZHex> "
                     "(take it with harmony-cli backup).\n";
        return 1;
    }
    if (yes && out.empty()) {
        std::cerr << "Writing needs the file to write: --out <file.EZHex>.\n";
        return 1;
    }

    const auto source = harmony::ConfigDocument::open(path(args[2]));
    if (!source) {
        std::cerr << "Error: " << source.error().message << "\n";
        return 2;
    }

    // Имена профиля читает ядро (`harmony/core/profileKeys.h`) — тот же источник, что и
    // приложение. Место ячейки берётся из `position`, если оно задано; иначе читатель
    // использует порядок файла внутри command slots или фиксированных ячеек экрана.
    std::vector<std::string> zones;
    std::vector<harmony::ScreenCell> cells;
    if (!profileFile.empty()) {
        const auto names = harmony::profileNames(readTextFile(profileFile));
        if (!names) {
            std::cerr << "Error: " << names.error().message << "\n";
            return 2;
        }
        zones = names->zones;
        cells = names->cells;
        std::cout << "Names from the profile file: zones " << zones.size()
                  << ", screen cells " << cells.size()
                  << " (places from profile.position when present, otherwise file order).\n";
    } else {
        std::cout << "No profile file: names come from the configuration, so physical keys are "
                     "not recognised and every button gets a screen position. Use --profile "
                     "app/resources/remotes/<model>/profile.json for a device its profile knows.\n";
    }

    const auto baseBytes = readBytes(base);
    if (baseBytes.empty()) {
        std::cerr << "Cannot read the base snapshot: " << base.string() << "\n";
        return 2;
    }

    const harmony::MigrationInput input{.source = *source, .targetModel = targetModel,
                                        .profileKeys = zones, .deviceCells = cells,
                                        .activityCells = cells, .baseEzHex = baseBytes};
    const auto run = harmony::runModelMigration(input);
    if (!run) {
        std::cerr << "Error: " << run.error().message << "\n";
        return 2;
    }

    printReport(run->migrated.report);
    printProblems(run->problems);

    if (!run->ready()) {
        std::cerr << "The file is not ready to write: the report named losses or the check "
                     "found errors. Nothing was saved.\n";
        return 3;
    }

    if (!out.empty()) {
        // Существующий файл не затирается — то же правило, что у `backup` (freePath +
        // writeFileNew), потому что владелец мог сохранить сюда предыдущий перенос.
        const std::filesystem::path file = freePath(out);
        if (file.empty()) {
            std::cerr << "Error: no free file name next to " << out.string() << "\n";
            return 2;
        }
        if (!writeFileNew(file, run->package)) {
            std::cerr << "Error: could not write the file " << file.string() << "\n";
            return 2;
        }
        out = file;
        std::cout << "Saved: " << out.string() << " (" << run->package.size() << " bytes)\n";
    }

    if (!yes) {
        std::cout << "Nothing was written to the remote. To write: --yes (a fresh backup of "
                      "the remote is made for a normal write, unless --no-backup is used for an "
                      "experimental run, and the write right is decided by the core).\n";
        return 0;
    }

    // Запись — тем же путём, что команда `write`: право записи решает ядро, перед записью
    // обязателен свежий бэкап пульта: исключение — экспериментальный прогон или
    // названная владельцем точка возврата (I12); рабочую конфигурацию для точки возврата
    // выбирает владелец, программа её не оценивает;
    // для неподтверждённой модели нужно --experimental.
    return runWrite(out, host, false, experimental, noBackup, returnPoint);
}

} // namespace harmony::cli
