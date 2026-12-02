/**
 * @file cliFilesTest.cpp
 * @brief Запись резервных копий консольной утилиты: свободное имя и запись через временный файл.
 */

#include "../cli/src/cliFiles.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

/// Временная папка теста; удаляется вместе с содержимым.
struct TempFolder {
    std::filesystem::path path;
    TempFolder() {
        path = std::filesystem::temp_directory_path() /
               ("harmony-cli-files-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(path);
    }
    ~TempFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

std::vector<std::uint8_t> readBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

} // namespace

// Бэкап перед обычной записью обязателен, потому что другого способа вернуть конфигурацию нет.
// --no-backup снимает это правило для экспериментального прогона: во время проверки
// конфигурация пульта заведомо не рабочая, и терять нечего. Вне эксперимента точка возврата
// должна быть названа и существовать. Рабочую конфигурацию выбирает владелец — по файлу
// программа не может знать, работала ли она на пульте.
TEST(CliFiles, NoBackupNeedsANamedReturnPointOutsideAnExperimentalRun) {
    const TempFolder folder;
    const std::filesystem::path point = folder.path / "Harmony-1100-20261123-1717.remote.json";

    EXPECT_FALSE(harmony::cli::noBackupError(false, point).empty()) << "без флага бэкап обязателен";
    EXPECT_FALSE(harmony::cli::noBackupError(true, {}).empty()) << "без названной точки возврата писать нельзя";
    EXPECT_FALSE(harmony::cli::noBackupError(true, point).empty()) << "файла точки возврата нет";

    harmony::cli::writeFileNew(point, std::vector<std::uint8_t>{1, 2, 3});
    EXPECT_TRUE(harmony::cli::noBackupError(true, point).empty())
        << "точка возврата названа и существует — бэкап не нужен";

    // Экспериментальный прогон модели пишется без копии, даже когда точка возврата не названа.
    EXPECT_TRUE(harmony::cli::noBackupError(true, {}, true).empty())
        << "проверочный прогон не требует копии";
    EXPECT_FALSE(harmony::cli::noBackupError(false, {}, true).empty())
        << "эксперимент не снимает правило без --no-backup";
}

TEST(CliFiles, FreePathKeepsExistingFiles) {
    const TempFolder folder;
    const auto wanted = folder.path / "backup.EZHex";
    EXPECT_EQ(harmony::cli::freePath(wanted), wanted);

    ASSERT_TRUE(harmony::cli::writeFileAtomic(wanted, {1}));
    EXPECT_EQ(harmony::cli::freePath(wanted), folder.path / "backup-2.EZHex");

    ASSERT_TRUE(harmony::cli::writeFileAtomic(folder.path / "backup-2.EZHex", {2}));
    EXPECT_EQ(harmony::cli::freePath(wanted), folder.path / "backup-3.EZHex");
}

TEST(CliFiles, WriteLeavesNoTemporaryFile) {
    const TempFolder folder;
    const auto file = folder.path / "copy.EZHex";
    const std::vector<std::uint8_t> bytes = {0x50, 0x4B, 0x03, 0x04};

    ASSERT_TRUE(harmony::cli::writeFileAtomic(file, bytes));

    EXPECT_EQ(readBytes(file), bytes);
    EXPECT_FALSE(std::filesystem::exists(folder.path / "copy.EZHex.tmp"));
}

TEST(CliFiles, FailedWriteKeepsNothing) {
    const TempFolder folder;
    // Папки нет: записать некуда, и на её месте не должно появиться ни копии, ни временного файла.
    const auto file = folder.path / "missing" / "copy.EZHex";

    EXPECT_FALSE(harmony::cli::writeFileAtomic(file, {1, 2, 3}));

    EXPECT_FALSE(std::filesystem::exists(file));
    EXPECT_FALSE(std::filesystem::exists(folder.path / "missing" / "copy.EZHex.tmp"));
}

TEST(CliFiles, ExclusiveWriteSupportsUnicodeAndKeepsExistingBytes) {
    const TempFolder folder;
    const auto file = folder.path / std::filesystem::path(u8"копия.EZHex");
    const std::vector<std::uint8_t> bytes{0, 1, 0xff, 0x0a};
    ASSERT_TRUE(harmony::cli::writeFileNew(file, bytes));
    EXPECT_EQ(readBytes(file), bytes);
    const std::vector<std::uint8_t> replacement{2, 3};
    EXPECT_FALSE(harmony::cli::writeFileNew(file, replacement));
    EXPECT_EQ(readBytes(file), bytes);
    EXPECT_FALSE(harmony::cli::writeFileNew(folder.path / "missing" / "copy.EZHex", bytes));
}
