/**
 * @file remoteDiagnosisTest.cpp
 * @brief Диагностический отчёт для тестировщика: состав текста, имена файлов, сверка снятий.
 *
 * Проверяется только сборка текста и сравнение: связь с пультом и окно в тесты не входят,
 * данные собираются в коде (правило 19).
 */

#include "../app/src/remoteDiagnosis.h"

#include "harmony/core/formats/remoteCapture.h"

#include <gtest/gtest.h>

#include <string>

using harmony::app::diagnosis::compare;
using harmony::app::diagnosis::fileLine;
using harmony::app::diagnosis::fileName;
using harmony::app::diagnosis::Report;
using harmony::app::diagnosis::Step;

namespace {

/// Снятие с заданными данными и skin: всё остальное — как у 665.
harmony::formats::RemoteCapture capture(std::vector<std::uint8_t> data, int skin = 75) {
    harmony::formats::RemoteCapture value;
    value.modelId = "665";
    value.model = "Harmony 665";
    value.identity.architecture = 14;
    value.identity.skin = skin;
    value.identity.flash = "0x15:0x1C";
    value.identity.board = "1.4.0";
    value.protocol = 14;
    value.firmware = "0.5";
    value.container = harmony::formats::CaptureContainer::EzHex;
    value.data = std::move(data);
    return value;
}

/// Отчёт с одним шагом: шапка проверяется отдельно, шаги — в своих тестах.
Report sampleReport() {
    Report report;
    report.started = "2026-12-15T12:10:33+03:00";
    report.program = "Harmony 0.8.0";
    report.os = "Windows 11 (10.0.22631)";
    report.qt = "Qt 6.8.1";
    report.model = "automatic detection";
    report.identity = "Harmony 665 (id 665): architecture 14, skin 75";
    report.journal = R"(C:\Users\tester\AppData\Roaming\Harmony\harmony.log)";
    return report;
}

} // namespace

TEST(RemoteDiagnosis, ReportTextKeepsTheOrderOfEverything) {
    Report report = sampleReport();
    report.usb = {"046d:c11d \"Logitech\" \"Harmony 665\" interface 0"};
    report.steps = {{"12:10:34", "Read configuration (before write)", "ok: 2268 bytes, 2.4 s", true}};
    report.files = {fileLine("Harmony-665-20261215-121034-before.EZHex", 3906, "abc")};
    report.result = "read ok, write not performed yet";

    const QString text = harmony::app::diagnosis::text(report);
    const QStringList lines = text.split(QLatin1Char('\n'));

    EXPECT_EQ(lines.at(0), QStringLiteral("Harmony remote diagnostics"));
    EXPECT_EQ(lines.at(1), QStringLiteral("Program: Harmony 0.8.0"));
    EXPECT_TRUE(text.contains(QStringLiteral("OS: Windows 11 (10.0.22631)")));
    EXPECT_TRUE(text.contains(QStringLiteral("Started: 2026-12-15T12:10:33+03:00")));
    EXPECT_TRUE(text.contains(QStringLiteral("Remote: Harmony 665 (id 665): architecture 14, skin 75")));
    EXPECT_TRUE(text.contains(QStringLiteral("  046d:c11d \"Logitech\" \"Harmony 665\" interface 0")));
    EXPECT_TRUE(text.contains(QStringLiteral("  12:10:34  Read configuration (before write) — ok: 2268 bytes, 2.4 s")));
    EXPECT_TRUE(text.contains(QStringLiteral("Harmony-665-20261215-121034-before.EZHex — 3906 bytes, SHA-256 abc")));
    EXPECT_TRUE(text.contains(QStringLiteral("Program journal: C:\\Users\\tester\\AppData\\Roaming\\Harmony\\harmony.log")));
    EXPECT_TRUE(text.endsWith(QStringLiteral("Result: read ok, write not performed yet\n")));
}

TEST(RemoteDiagnosis, ReportTextSaysWhenThereIsNothingToList) {
    Report report = sampleReport();
    report.identity.clear();

    const QString text = harmony::app::diagnosis::text(report);
    EXPECT_TRUE(text.contains(QStringLiteral("Remote: not identified")));
    EXPECT_TRUE(text.contains(QStringLiteral("  (none found)"))); // USB
    EXPECT_TRUE(text.contains(QStringLiteral("  (none)\n")));      // шаги
    EXPECT_TRUE(text.contains(QStringLiteral("  (none)\n")));      // файлы
}

TEST(RemoteDiagnosis, FileNamesCarryModelTimeStageAndSuffix) {
    const QDateTime moment(QDate(2026, 12, 15), QTime(12, 10, 33));
    EXPECT_EQ(fileName(QStringLiteral("665"), moment, QStringLiteral("before"), QStringLiteral(".remote.json")),
              QStringLiteral("Harmony-665-20261215-121033-before.remote.json"));
    EXPECT_EQ(fileName(QStringLiteral("665"), moment, QStringLiteral("backup"), QStringLiteral(".EZHex")),
              QStringLiteral("Harmony-665-20261215-121033-backup.EZHex"));
    // Модель ещё не известна — имя не должно начинаться с пустого места.
    EXPECT_EQ(fileName(QString(), moment, QStringLiteral("before"), QStringLiteral(".EZHex")),
              QStringLiteral("Harmony-remote-20261215-121033-before.EZHex"));
}

TEST(RemoteDiagnosis, FileLineNamesSizeAndDigest) {
    EXPECT_EQ(fileLine(QStringLiteral("a.EZHex"), 3906, QStringLiteral("deadbeef")),
              QStringLiteral("a.EZHex — 3906 bytes, SHA-256 deadbeef"));
}

TEST(RemoteDiagnosis, CompareCallsIdenticalDataIdentical) {
    const auto before = capture({1, 2, 3, 4});
    const auto after = capture({1, 2, 3, 4});
    const auto match = compare(before, after);
    EXPECT_TRUE(match.sameData);
    EXPECT_TRUE(match.detail.contains(QStringLiteral("identical")));
    EXPECT_TRUE(match.detail.contains(QStringLiteral("same")));
    EXPECT_FALSE(match.detail.contains(QStringLiteral("DIFFERENT")));
}

TEST(RemoteDiagnosis, CompareNotesChangedData) {
    const auto before = capture({1, 2, 3, 4});
    const auto after = capture({1, 2, 3, 5});
    const auto match = compare(before, after);
    EXPECT_FALSE(match.sameData);
    EXPECT_TRUE(match.detail.contains(QStringLiteral("DIFFERENT")));
    // Суммы обеих сторон в отчёте: по ним видно, что именно изменилось.
    EXPECT_TRUE(match.detail.contains(QStringLiteral("4 bytes")));
}

TEST(RemoteDiagnosis, CompareNotesAnotherRemote) {
    const auto before = capture({1, 2, 3, 4});
    const auto after = capture({1, 2, 3, 4}, 99);
    const auto match = compare(before, after);
    EXPECT_TRUE(match.sameData); // данные совпали
    EXPECT_TRUE(match.detail.contains(QStringLiteral("skin 75")));
    EXPECT_TRUE(match.detail.contains(QStringLiteral("skin 99")));
    EXPECT_TRUE(match.detail.contains(QStringLiteral("DIFFERENT"))); // но это другой skin
}
