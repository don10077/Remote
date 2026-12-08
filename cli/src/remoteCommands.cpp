/**
 * @file remoteCommands.cpp
 * @brief Команды, работающие с подключённым пультом.
 */

#include "remoteCommands.h"
#include "cliCommon.h"
#include "cliFiles.h"

#include "harmony/core/configDiff.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/ir/irSignal.h"
#include "harmony/core/remotePreferences.h"
#include "harmony/core/writePolicy.h"
#include "harmony/transport/usbNetLink.h"
#include "harmony/transport/remoteServices.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <ctime>
#include <fstream>
#include <iostream>
#include <optional>
#include <vector>

#ifdef _WIN32
// GCC 16 для mingw-w64 определяет NOMINMAX в os_defines.h, поэтому проверяем
// перед определением: иначе повторное #define ловится как -Werror.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// shellapi.h требует windows.h, поэтому подключается после него.
#include <shellapi.h>
#endif

namespace harmony::cli {
namespace {

/// Нажат Ctrl-C: чтение или запись отменяются через printProgress, а не убийством процесса.
std::atomic<bool> cancelRequested{false};
static_assert(std::atomic<bool>::is_always_lock_free, "the flag is set from a signal handler");

#ifdef _WIN32
BOOL WINAPI onConsoleControl(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        cancelRequested = true;
        return TRUE;
    }
    return FALSE;
}
#else
void onInterrupt(int /*signal*/) {
    cancelRequested = true;
}
#endif

/// Перехватывает Ctrl-C на время обмена с пультом.
void catchInterrupt() {
#ifdef _WIN32
    SetConsoleCtrlHandler(onConsoleControl, TRUE);
#else
    std::signal(SIGINT, onInterrupt);
#endif
}

/// Печатает прогресс одной строкой: «Запись: 45%».
bool printProgress(harmony::transport::Stage stage, std::size_t done, std::size_t total) {
    using harmony::transport::Stage;
    const char* name = stage == Stage::Read      ? "Reading"
                       : stage == Stage::Write   ? "Writing"
                       : stage == Stage::Verify  ? "Verifying"
                       : stage == Stage::Restart ? "Restarting the remote"
                       : stage == Stage::SetTime ? "Clock"
                                                 : "Connecting";
    std::cout << "\r" << name << ": " << (total > 0 ? done * 100 / total : 0) << "%    " << std::flush;
    if (!cancelRequested) {
        return true;
    }
    if (stage == Stage::Read || stage == Stage::Write) {
        return false;
    }
    // Проверку, перезапуск и часы транспорт не прерывает: пульт уже применяет конфигурацию.
    static bool told = false;
    if (!told) {
        told = true;
        std::cout << "\nCannot cancel now: the remote is applying the configuration.\n";
    }
    return true;
}

/**
 * @brief Сохранить резервную копию, не затирая существующий файл.
 *
 * Если файл с таким именем уже есть, к имени добавляется номер (freePath); запись — через
 * временный файл (writeFileAtomic), поэтому при сбое на диске не остаётся недописанной копии.
 * @param wanted Желаемое имя.
 * @param bytes Содержимое.
 * @return Путь, куда записано; пусто — не удалось (сообщение уже напечатано).
 */
std::filesystem::path saveCopy(const std::filesystem::path& wanted, const std::vector<std::uint8_t>& bytes) {
    const std::filesystem::path path = harmony::cli::freePath(wanted);
    if (path.empty()) {
        std::cerr << "Error: no free file name next to " << wanted.string() << "\n";
        return {};
    }
    if (!harmony::cli::writeFileAtomic(path, bytes)) {
        std::cerr << "Error: could not write the file " << path.string() << "\n";
        return {};
    }
    if (path != wanted) {
        std::cout << wanted.string() << " already exists, saved under another name.\n";
    }
    return path;
}

/// Подпись значения настройки: «On», «24-hour» или само число.
std::string preferenceText(const harmony::RemotePreference& preference, const std::string& value) {
    for (const auto& item : preference.choices) {
        if (item.value == value) {
            return std::string(item.label) + " (" + value + ")";
        }
    }
    return value;
}

/// Допустимые значения настройки для подсказки.
std::string preferenceRange(const harmony::RemotePreference& preference) {
    if (preference.choices.empty()) {
        return std::to_string(preference.min) + "…" + std::to_string(preference.max);
    }
    std::string out;
    for (const auto& item : preference.choices) {
        out += (out.empty() ? "" : ", ") + std::string(item.value) + " = " + std::string(item.label);
    }
    return out;
}

} // namespace

/// Команда backup: конфигурация с пульта → файл .EZHex.
int runBackup(const std::filesystem::path& file, const std::string& host) {
    harmony::transport::UsbNetLink link;
    if (!connectRemote(link, host)) {
        return 2;
    }
    catchInterrupt();
    auto ezhex = link.readConfig(printProgress);
    std::cout << "\n";
    if (!ezhex) {
        std::cerr << "Error: " << ezhex.error().message << "\n";
        return 2;
    }
    const std::filesystem::path saved = saveCopy(file, *ezhex);
    if (saved.empty()) {
        return 2;
    }
    std::cout << "Saved: " << saved.string() << " (" << ezhex->size() << " bytes)\n";
    return 0;
}

/**
 * @brief Команда write: проверка, резервная копия с пульта, отличия, затем запись.
 * @param path Что записать.
 * @param host Адрес пульта.
 * @param force Писать и с ошибками проверки, и если копию с пульта не удалось разобрать.
 * @param experimental Разрешение владельца на один экспериментальный прогон модели (D3).
 * @param noBackup Писать без копии — разрешено при экспериментальном прогоне, иначе только
 *                с названной точкой возврата (I12).
 * @param returnPoint Файл, куда конфигурация пульта уже сохранена.
 * @return 0 — записано, 2 — ошибка, 3 — в конфигурации ошибки (без --force).
 */
int runWrite(const std::filesystem::path& path, const std::string& host, bool force,
             bool experimental, bool noBackup, const std::filesystem::path& returnPoint) {
    // Правило точки возврата (I12): вне эксперимента без названного файла копия перед записью
    // обязательна. Проверочный прогон модели копии не требует.
    if (noBackup) {
        const auto reason = noBackupError(true, returnPoint, experimental);
        if (!reason.empty()) {
            std::cerr << "Error: " << reason << "\n";
            return 2;
        }
    }
    const auto document = harmony::ConfigDocument::open(path);
    if (!document) {
        std::cerr << "Error: " << document.error().message << "\n";
        return 2;
    }
    // Право записи решает ядро (canWriteTo). cli только передаёт разрешение владельца
    // на один прогон модели и не решает сам (W1). Строка живёт до конца функции.
    const std::string grant = experimental ? std::string(document->targetModel().id) : std::string();
    if (harmony::canWriteTo(*document, grant).verdict == harmony::WriteVerdict::ExperimentalGranted) {
        std::cout << "Experimental run: writing to model " << document->targetModel().name
                  << " is not confirmed on a real remote.\n";
    }
    // Проверяем, что конфигурация собирается, ещё до связи с пультом.
    if (auto check = document->toEzHex(true, grant); !check) {
        std::cerr << "Error: " << check.error().message << "\n";
        return 2;
    }
    // Как в приложении: с ошибками проверки часть кнопок на пульте молча не сработает.
    if (const auto problems = document->check();
        harmony::countProblems(problems, harmony::Problem::Severity::Error) > 0) {
        printProblems(problems);
        if (!force) {
            std::cerr << "Error: the configuration has errors; some buttons or steps will not work on the remote.\n"
                         "Fix them (harmony-cli check <path> --fix) or add --force to write anyway.\n";
            return 3;
        }
    }
    harmony::transport::UsbNetLink link;
    if (!connectRemote(link, host)) {
        return 2;
    }
    catchInterrupt();

    // Чтение пульта нужно всегда: с него берутся настройки RF-бластеров и с ним сравнивается
    // записываемое. Копия обязательна вне эксперимента: другого способа вернуть прежнюю
    // конфигурацию нет; проверочный прогон модели копии не требует.
    char stamp[32] = {};
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", std::localtime(&now));
    const std::filesystem::path wantedBackup = std::string("harmony-backup-") + stamp + ".EZHex";
    auto current = link.readConfig(printProgress);
    std::cout << "\n";
    if (!current) {
        std::cerr << "Error: " << current.error().message << " — writing cancelled\n";
        return 2;
    }
    const std::filesystem::path backup = noBackup ? std::filesystem::path() : saveCopy(wantedBackup, *current);
    if (!noBackup && backup.empty()) {
        std::cerr << "Error: could not save the backup — writing cancelled\n";
        return 2;
    }
    if (noBackup) {
        std::cout << (returnPoint.empty() ? "No backup: experimental run"
                                          : "No backup: the point of return is " + returnPoint.string())
                  << "\n";
    } else {
        std::cout << "Backup: " + backup.string() << "\n";
    }

    // Настройки RF-бластеров — с пульта, как они сейчас (их меняют на самом пульте).
    const auto onRemote = harmony::ConfigDocument::fromEzHex(*current, "remote");
    if (onRemote) {
        std::cout << "Changes on the remote:\n";
        printChanges(harmony::compareConfigurations(*onRemote, *document));
    } else {
        std::cerr << "Warning: the remote's configuration could not be read (" << onRemote.error().message
                  << "): its RF blaster settings will be replaced by those of the file being written.\n";
        if (!force) {
            std::cerr << "Writing cancelled; add --force to write anyway.\n";
            return 2;
        }
    }
    const auto ezhex = onRemote ? document->toEzHexKeepingRemoteRf(*onRemote, grant)
                                : document->toEzHex(true, grant);
    if (!ezhex) {
        std::cerr << "Error: " << ezhex.error().message << "\n";
        return 2;
    }
    if (cancelRequested) {
        std::cerr << "Writing cancelled. " << (noBackup ? "Nothing was written." : "The backup is kept.")
                  << "\n";
        return 2;
    }
    auto written = link.writeConfig(*ezhex, printProgress);
    std::cout << "\n";
    if (!written) {
        std::cerr << "Error: " << written.error().message << "\n";
        return 2;
    }
    std::cout << "Done: configuration written, remote restarted.\n";
    return 0;
}

/// Команда learn: выучить сигнал и напечатать протокол и длительности.
int runLearn(const std::string& host) {
    harmony::transport::UsbNetLink link;
    if (!connectRemote(link, host)) {
        return 2;
    }
    std::cout << "Point the original remote at the Harmony and press a button (waiting 30 seconds)...\n";
    auto signal = link.learnIr({}, std::chrono::seconds(30));
    if (!signal) {
        std::cerr << "Error: " << signal.error().message << "\n";
        return 2;
    }
    std::cout << harmony::ir::describe(*signal) << "\nCarrier, Hz: " << signal->frequency
              << "\nDurations, µs (+pulse/−gap):";
    for (const int duration : signal->durations) {
        std::cout << " " << duration;
    }
    std::cout << "\n";
    return 0;
}

/**
 * @brief Команда settings: настройки пульта — подключённого или в файле конфигурации.
 * @param path Пусто — подключённый пульт.
 * @param host Адрес пульта.
 */
int runSettings(const std::filesystem::path& path, const std::string& host) {
    std::optional<harmony::ConfigDocument> document;
    if (!path.empty()) {
        auto opened = harmony::ConfigDocument::open(path);
        if (!opened) {
            std::cerr << "Error: " << opened.error().message << "\n";
            return 2;
        }
        document = std::move(*opened);
    }
    for (const auto& preference : harmony::remotePreferences()) {
        std::string value;
        if (document) {
            value = document->remotePreference(preference.key).value_or("— (the remote keeps its own)");
        } else {
            auto read = harmony::transport::readRemoteSetting(host, preference.endpoint());
            if (!read) {
                std::cerr << "Error: " << read.error().message << "\n";
                return 2;
            }
            value = *read;
        }
        std::cout << "  " << preference.key << "\t" << preference.label << ": "
                  << preferenceText(preference, value) << "\n";
    }
    return 0;
}

/**
 * @brief Команда set: меняет настройку на пульте или в файле конфигурации.
 * @param path Пусто — подключённый пульт.
 * @param host Адрес пульта.
 */
int runSet(std::string_view key, const std::string& value, const std::filesystem::path& path,
           const std::string& host) {
    const auto* preference = harmony::findRemotePreference(key);
    if (preference == nullptr) {
        std::cerr << "Unknown setting: " << key << ". Settings:";
        for (const auto& item : harmony::remotePreferences()) {
            std::cerr << " " << item.key;
        }
        std::cerr << "\n";
        return 1;
    }
    if (auto checked = harmony::checkPreferenceValue(*preference, value); !checked) {
        std::cerr << "Error: " << checked.error().message << " (" << preferenceRange(*preference) << ")\n";
        return 1;
    }
    if (path.empty()) {
        auto written = harmony::transport::writeRemoteSetting(host, preference->endpoint(), value);
        if (!written) {
            std::cerr << "Error: " << written.error().message << "\n";
            return 2;
        }
        std::cout << preference->label << ": " << preferenceText(*preference, value) << "\n";
        return 0;
    }
    auto document = harmony::ConfigDocument::open(path);
    if (!document) {
        std::cerr << "Error: " << document.error().message << "\n";
        return 2;
    }
    if (document->ezhexFile().empty()) {
        std::cerr << "Error: remote settings are stored only in an .EZHex file\n";
        return 2;
    }
    if (auto changed = document->setRemotePreference(key, value); !changed) {
        std::cerr << "Error: " << changed.error().message << "\n";
        return 2;
    }
    if (auto saved = saveArchive(*document); !saved) {
        std::cerr << "Error: " << saved.error().message << "\n";
        return 2;
    }
    std::cout << preference->label << ": " << preferenceText(*preference, value)
              << " — saved; it takes effect when the configuration is written\n";
    return 0;
}

/// Команда log или shell: вывод команды в консоли пульта.
int runShell(const std::string& command, const std::string& host) {
    auto output = command.empty() ? harmony::transport::readRemoteLog(host)
                                  : harmony::transport::runRemoteShell(host, command);
    if (!output) {
        std::cerr << "Error: " << output.error().message << "\n";
        return 2;
    }
    std::cout << *output << "\n";
    return 0;
}

int runPair(const std::string& host, int waitSeconds) {
    if (waitSeconds < 0) {
        std::cerr << "Error: the wait time cannot be negative\n";
        return 1;
    }
    std::cout << "The remote searches for the RF extender for " << waitSeconds
              << " seconds. Put the extender into pairing mode now"
              << " (hold its pairing button until the LED blinks).\n";
    auto found = harmony::transport::startExtenderPairing(
        host, std::chrono::seconds(waitSeconds == 0 ? 0 : waitSeconds));
    if (!found) {
        std::cerr << "Error: " << found.error().message << "\n";
        return 2;
    }
    if (!*found) {
        std::cout << "The remote did not report a new module within the wait time."
                  << " Put the extender into pairing mode and try again;\n"
                  << "then read the configuration again — the address lands in XmlUserRfSetting.xml.\n";
        return 1;
    }
    std::cout << "The remote found the extender. Read the configuration again\n"
              << "to get its address (platformconfig/XmlUserRfSetting.xml).\n";
    return 0;
}

int runRf(const std::string& host, std::string_view event, int listenSeconds) {
    if (listenSeconds < 0) {
        std::cerr << "Error: the listen time cannot be negative\n";
        return 1;
    }
    // Готовое сообщение шлём как есть; голое имя оборачиваем так же, как это делает
    // интерфейс пульта (afterglow: имя в <Name>, пустые <Params>).
    std::string message(event);
    if (!message.empty() && !message.starts_with('<')) {
        message = "<Event><Payload><Name>" + std::string(event) + "</Name><Params></Params></Payload></Event>";
    }
    auto events = harmony::transport::exchangeRemoteEvent(
        host, message, std::chrono::seconds(listenSeconds));
    if (!events) {
        std::cerr << "Error: " << events.error().message << "\n";
        return 2;
    }
    std::cout << (message.empty() ? "listening" : "sent: " + message) << "; answers: "
              << events->size() << "\n";
    for (const auto& answer : *events) {
        std::cout << "  " << answer << "\n";
    }
    return 0;
}

int runGet(const std::string& host, const std::string& path, const std::filesystem::path& outFile) {
    auto resource = harmony::transport::downloadRemoteResource(host, path);
    if (!resource) {
        std::cerr << "Error: " << resource.error().message << "\n";
        return 2;
    }
    if (resource->status != 0 && (resource->status < 200 || resource->status >= 300)) {
        std::cerr << "Error: the remote answered " << resource->status << " for " << path << "\n";
        if (!resource->body.empty()) {
            std::cerr << resource->body.substr(0, 400) << "\n";
        }
        return 2;
    }
    std::ofstream file(outFile, std::ios::binary | std::ios::trunc);
    if (!file) {
        std::cerr << "Error: cannot write " << outFile.string() << "\n";
        return 2;
    }
    file.write(resource->body.data(), static_cast<std::streamsize>(resource->body.size()));
    file.close();
    std::cout << "wrote " << resource->body.size() << " bytes to " << outFile.string()
              << (resource->status == 0 ? " (no status line)" : "") << "\n";
    return 0;
}

int runFtp(const std::string& host, const std::string& path, const std::filesystem::path& outFile) {
    auto body = harmony::transport::downloadRemoteFileFtp(host, path);
    if (!body) {
        std::cerr << "Error: " << body.error().message << "\n";
        return 2;
    }
    std::ofstream file(outFile, std::ios::binary | std::ios::trunc);
    if (!file) {
        std::cerr << "Error: cannot write " << outFile.string() << "\n";
        return 2;
    }
    file.write(body->data(), static_cast<std::streamsize>(body->size()));
    file.close();
    std::cout << "wrote " << body->size() << " bytes to " << outFile.string() << "\n";
    return 0;
}

int runFtpPut(const std::string& host, const std::filesystem::path& inFile, const std::string& path) {
    std::ifstream file(inFile, std::ios::binary);
    if (!file) {
        std::cerr << "Error: cannot read " << inFile.string() << "\n";
        return 2;
    }
    file.seekg(0, std::ios::end);
    const auto size = file.tellg();
    if (size < 0) {
        std::cerr << "Error: cannot size " << inFile.string() << "\n";
        return 2;
    }
    std::string body(static_cast<std::size_t>(size), '\0');
    file.seekg(0, std::ios::beg);
    if (!body.empty()) {
        file.read(body.data(), static_cast<std::streamsize>(body.size()));
    }
    file.close();

    auto sent = harmony::transport::uploadRemoteFileFtp(
        host, path,
        std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(body.data()), body.size()));
    if (!sent) {
        std::cerr << "Error: " << sent.error().message << "\n";
        return 2;
    }
    std::cout << "wrote " << body.size() << " bytes to " << path << "\n";
    return 0;
}

} // namespace harmony::cli
