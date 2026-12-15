/**
 * @file remoteDiagnosis.cpp
 * @brief Сборка diagnostics.txt и сверка двух снятий без окон и связи с пультом.
 */

#include "remoteDiagnosis.h"

#include "harmony/core/formats/digest.h"

namespace harmony::app::diagnosis {

namespace {

/// Список с отступом; пустой список показывает, что данных нет.
void appendList(QStringList& lines, const QStringList& items, const QString& empty) {
    if (items.isEmpty()) {
        lines << QStringLiteral("  ") + empty;
        return;
    }
    for (const QString& item : items) {
        lines << QStringLiteral("  ") + item;
    }
}

} // namespace

QString text(const Report& report) {
    QStringList lines;
    lines << QStringLiteral("Harmony remote diagnostics");
    lines << QStringLiteral("Program: ") + report.program;
    lines << QStringLiteral("OS: ") + report.os;
    lines << QStringLiteral("Qt: ") + report.qt;
    lines << QStringLiteral("Started: ") + report.started;
    lines << QStringLiteral("Model asked: ") + report.model;
    lines << QStringLiteral("Remote: ") + (report.identity.isEmpty() ? QStringLiteral("not identified")
                                                                    : report.identity);
    lines << QString();
    lines << QStringLiteral("USB HID devices (Logitech):");
    appendList(lines, report.usb, QStringLiteral("(none found)"));
    lines << QString();
    lines << QStringLiteral("Steps:");
    if (report.steps.isEmpty()) {
        lines << QStringLiteral("  (none)");
    }
    for (const Step& step : report.steps) {
        lines << QStringLiteral("  %1  %2 — %3").arg(step.time, step.name, step.result);
    }
    lines << QString();
    lines << QStringLiteral("Files:");
    appendList(lines, report.files, QStringLiteral("(none)"));
    if (!report.journal.isEmpty()) {
        lines << QString();
        lines << QStringLiteral("Program journal: ") + report.journal;
    }
    lines << QString();
    lines << QStringLiteral("Result: ") + report.result;
    return lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString fileName(const QString& modelId, const QDateTime& now, const QString& stage, const QString& suffix) {
    const QString model = modelId.isEmpty() ? QStringLiteral("remote") : modelId;
    return QStringLiteral("Harmony-%1-%2-%3%4")
        .arg(model, now.toString(QStringLiteral("yyyyMMdd-HHmmss")), stage, suffix);
}

QString fileLine(const QString& name, qint64 size, const QString& sha256) {
    return QStringLiteral("%1 — %2 bytes, SHA-256 %3").arg(name).arg(size).arg(sha256);
}

Match compare(const formats::RemoteCapture& before, const formats::RemoteCapture& after) {
    const auto digest = [](const formats::Bytes& data) {
        return QString::fromStdString(formats::sha256Hex(data));
    };
    Match match;
    match.sameData = before.data == after.data;
    QStringList lines;
    const bool sameRemote = before.modelId == after.modelId && before.identity.architecture == after.identity.architecture &&
                            before.identity.skin == after.identity.skin && before.protocol == after.protocol;
    lines << QStringLiteral("Remote: %1 (id %2, architecture %3, skin %4, protocol %5) before; "
                            "%6 (id %7, architecture %8, skin %9, protocol %10) after — %11")
                 .arg(QString::fromStdString(before.model), QString::fromStdString(before.modelId))
                 .arg(before.identity.architecture)
                 .arg(before.identity.skin)
                 .arg(before.protocol)
                 .arg(QString::fromStdString(after.model), QString::fromStdString(after.modelId))
                 .arg(after.identity.architecture)
                 .arg(after.identity.skin)
                 .arg(after.protocol)
                 .arg(sameRemote ? QStringLiteral("same") : QStringLiteral("DIFFERENT"));
    lines << QStringLiteral("Data: %1 bytes, SHA-256 %2 before; %3 bytes, SHA-256 %4 after — %5")
                 .arg(before.data.size())
                 .arg(digest(before.data))
                 .arg(after.data.size())
                 .arg(digest(after.data))
                 .arg(match.sameData ? QStringLiteral("identical") : QStringLiteral("DIFFERENT"));
    match.detail = lines.join(QLatin1Char('\n'));
    return match;
}

} // namespace harmony::app::diagnosis
