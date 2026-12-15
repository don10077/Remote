/**
 * @file remoteDiagnosisDialog.cpp
 * @brief Диагностический прогон: снять конфигурацию в двух форматах, записать её же
 *        обратно, снять ещё раз и сложить отчёт с журналом в одну папку.
 */

#include "remoteDiagnosisDialog.h"

#include "../appSettings.h"
#include "../configLibrary.h"
#include "../journal.h"
#include "../labels.h"
#include "journalDialog.h"

#include "harmony/core/formats/digest.h"
#include "harmony/core/formats/remoteCapture.h"
#include "harmony/transport/concordTransfer.h"
#include "harmony/transport/hidChannel.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <QThread>
#include <QTime>
#include <QUrl>
#include <QVBoxLayout>

#include <filesystem>
#include <span>

namespace harmony::app {

namespace {

/// Перевод строки отчёта и подсказок: контекст совпадает с именем класса окна.
QString text(const char* source) {
    return QCoreApplication::translate("RemoteDiagnosisDialog", source);
}

transport::Endpoint endpoint() {
    return {settings::remoteHost().toStdString(), static_cast<std::uint16_t>(settings::remotePort())};
}

std::span<const std::uint8_t> bytesOf(const QByteArray& bytes) {
    return {reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())};
}

QString digestOf(std::span<const std::uint8_t> bytes) {
    return QString::fromStdString(formats::sha256Hex(bytes));
}

QByteArray readBytes(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool saveBytes(const QString& path, const QByteArray& bytes) {
    QSaveFile out(path);
    return out.open(QIODevice::WriteOnly) && out.write(bytes) == bytes.size() && out.commit();
}

/// Поля опознания подключённого пульта одной строкой для отчёта.
QString identityText(const transport::TransferInfo& info) {
    return QStringLiteral("%1 (id %2): architecture %3, protocol %4, skin %5, firmware %6, board %7, "
                          "flash %8, %9, capacity %10, catalog write %11")
        .arg(QString::fromStdString(info.remote.model), QString::fromStdString(info.modelId))
        .arg(info.remote.identity.architecture)
        .arg(info.protocol)
        .arg(info.remote.identity.skin)
        .arg(QString::fromStdString(info.remote.firmwareVersion))
        .arg(QString::fromStdString(info.remote.identity.board))
        .arg(QString::fromStdString(info.remote.identity.flash))
        .arg(info.network ? QStringLiteral("USB network") : QStringLiteral("USB HID"))
        .arg(info.capacity)
        .arg(info.writable ? QStringLiteral("allowed") : QStringLiteral("not allowed"));
}

/// Итог чтения и сохранения двух файлов.
struct ReadOutcome {
    bool ok = false;
    QString error;
    QString modelId;
    QString identity;
    QString jsonName;
    QString ezhexName;
    qint64 jsonSize = 0;
    qint64 ezhexSize = 0;
    QString jsonSha;
    QString ezhexSha;
    QString digest;
    qint64 payloadSize = 0;
    double seconds = 0;
};

/// Итог записи.
struct WriteOutcome {
    bool ok = false;
    QString error;
    QString backupName;
    qint64 backupSize = 0;
    QString backupSha;
    double seconds = 0;
};

/**
 * @brief Читает пульт и сохраняет *.remote.json и *.EZHex, проверяя оба файла с диска.
 * @param attempts Сколько раз пробовать подключиться (пульт может ещё перезапускаться).
 */
ReadOutcome readAndSave(const QString& folder, const QString& stage, int attempts,
                        const transport::ProgressHandler& progress) {
    ReadOutcome out;
    QString lastError;
    for (int attempt = 0; attempt < attempts; ++attempt) {
        if (attempt > 0) QThread::msleep(2000);
        transport::ConcordTransfer session;
        const auto connected = session.connect("auto", endpoint());
        if (!connected) {
            lastError = labels::errorText(connected.error());
            continue;
        }
        out.modelId = QString::fromStdString(connected->modelId);
        out.identity = identityText(*connected);
        QElapsedTimer timer;
        timer.start();
        auto data = session.read(progress);
        out.seconds = timer.elapsed() / 1000.0;
        if (!data) {
            lastError = labels::errorText(data.error());
            continue;
        }
        const auto capture = transport::makeCapture(*connected, std::move(*data));
        const auto json = formats::writeRemoteCapture(capture);
        if (!json) {
            out.error = labels::errorText(json.error());
            return out;
        }
        const QDateTime now = QDateTime::currentDateTime();
        out.jsonName = diagnosis::fileName(out.modelId, now, stage, QStringLiteral(".remote.json"));
        out.ezhexName = diagnosis::fileName(out.modelId, now, stage, QStringLiteral(".EZHex"));
        const QString jsonPath = QDir(folder).filePath(out.jsonName);
        const QString ezhexPath = QDir(folder).filePath(out.ezhexName);
        const QByteArray jsonBytes = QByteArray::fromStdString(*json);
        const QByteArray ezhexBytes(reinterpret_cast<const char*>(capture.data.data()),
                                    static_cast<qsizetype>(capture.data.size()));
        if (!saveBytes(jsonPath, jsonBytes) || !saveBytes(ezhexPath, ezhexBytes)) {
            out.error = text("Could not save the files.");
            return out;
        }
        // Проверка по файлам с диска — так их прочтёт получатель.
        const QByteArray savedJson = readBytes(jsonPath);
        const std::string savedText(savedJson.constData(), static_cast<std::size_t>(savedJson.size()));
        const auto parsed = formats::parseRemoteCapture(savedText);
        if (!parsed) {
            out.error = labels::errorText(parsed.error());
            return out;
        }
        if (const auto check = transport::inspectCapture(*parsed); !check) {
            out.error = labels::errorText(check.error());
            return out;
        }
        if (parsed->data != capture.data) {
            out.error = text("The saved file differs from what was read.");
            return out;
        }
        const QByteArray savedEzhex = readBytes(ezhexPath);
        if (savedEzhex != ezhexBytes) {
            out.error = text("The saved container differs from what was read.");
            return out;
        }
        if (const auto fileCheck = transport::inspectTransferFile(bytesOf(savedEzhex)); !fileCheck) {
            out.error = labels::errorText(fileCheck.error());
            return out;
        }
        out.jsonSize = savedJson.size();
        out.jsonSha = digestOf(bytesOf(savedJson));
        out.ezhexSize = savedEzhex.size();
        out.ezhexSha = digestOf(bytesOf(savedEzhex));
        out.payloadSize = static_cast<qint64>(parsed->data.size());
        out.digest = digestOf(parsed->data);
        out.ok = true;
        return out;
    }
    out.error = lastError.isEmpty() ? text("The remote did not answer.") : lastError;
    return out;
}

/**
 * @brief Пишет на пульт ровно тот файл, что снят ранее.
 *
 * Транспорт сам читает пульт перед записью и сохраняет резервную копию: без удачного
 * чтения записи не будет. Файл копии лежит рядом, в папке прогона.
 */
WriteOutcome writeSameFile(const QString& folder, const QString& modelId, const QString& file,
                           const transport::ProgressHandler& progress) {
    WriteOutcome out;
    const QByteArray bytes = readBytes(file);
    if (bytes.isEmpty()) {
        out.error = text("The file to write is missing.");
        return out;
    }
    transport::ConcordTransfer session;
    const auto connected = session.connect("auto", endpoint());
    if (!connected) {
        out.error = labels::errorText(connected.error());
        return out;
    }
    out.backupName = diagnosis::fileName(modelId, QDateTime::currentDateTime(), QStringLiteral("backup"),
                                         QStringLiteral(".EZHex"));
    const std::filesystem::path backup = std::filesystem::path(QDir(folder).filePath(out.backupName).toStdU16String());
    QElapsedTimer timer;
    timer.start();
    auto written = session.write(bytesOf(bytes), backup, false, progress);
    out.seconds = timer.elapsed() / 1000.0;
    if (!written) {
        out.error = labels::errorText(written.error());
        return out;
    }
    const QByteArray saved = readBytes(QDir(folder).filePath(out.backupName));
    out.backupSize = saved.size();
    out.backupSha = digestOf(bytesOf(saved));
    out.ok = true;
    return out;
}

} // namespace

RemoteDiagnosisDialog::RemoteDiagnosisDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Remote diagnostics"));
    resize(760, 480);

    report_.started = QDateTime::currentDateTime().toString(Qt::ISODate);
    report_.program = QStringLiteral("Harmony ") + QCoreApplication::applicationVersion();
    report_.os = QStringLiteral("%1 (%2, %3)")
                     .arg(QSysInfo::prettyProductName(), QSysInfo::kernelVersion(),
                          QSysInfo::currentCpuArchitecture());
    report_.qt = QStringLiteral("Qt %1 (built with %2)").arg(QString::fromLatin1(qVersion()),
                                                              QString::fromLatin1(QT_VERSION_STR));
    report_.model = tr("automatic detection");
    report_.journal = QDir::toNativeSeparators(journal::filePath());
    report_.result = QStringLiteral("started, nothing done yet");

    auto* layout = new QVBoxLayout(this);
    auto* description = new QLabel(
        tr("For sending to the developers: the program reads the remote's configuration into two files "
           "(*.remote.json and *.EZHex), then writes exactly the same file back, then reads the remote "
           "again. Everything is saved in one folder, and every step is written to the program journal "
           "(Help → Program journal).\n\n"
           "Connect only one Harmony remote by USB and close other remote software. The write step asks "
           "for confirmation: the remote will restart, and the previous configuration is saved next to "
           "the files first."),
        this);
    description->setWordWrap(true);
    layout->addWidget(description);

    auto* folderRow = new QHBoxLayout;
    folderRow->addWidget(new QLabel(tr("Folder for the files:"), this));
    folder_ = new QLineEdit(this);
    const QString documents = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    folder_->setText(QDir(documents.isEmpty() ? QDir::homePath() : documents)
                         .filePath(QStringLiteral("Harmony-diagnostics-") +
                                   QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss"))));
    folderRow->addWidget(folder_, 1);
    browse_ = new QPushButton(tr("Choose…"), this);
    connect(browse_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::chooseFolder);
    folderRow->addWidget(browse_);
    layout->addLayout(folderRow);

    status_ = new QLabel(tr("Step 1: read the remote's configuration."), this);
    status_->setWordWrap(true);
    status_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(status_);

    progress_ = new QProgressBar(this);
    progress_->setRange(0, 100);
    progress_->setValue(0);
    layout->addWidget(progress_);

    auto* top = new QHBoxLayout;
    read_ = new QPushButton(tr("1. Read the configuration"), this);
    read_->setToolTip(tr("Saves two files: *.remote.json with the remote's details and *.EZHex with the "
                         "configuration itself. The remote is not changed."));
    write_ = new QPushButton(tr("2. Write the same file back"), this);
    write_->setToolTip(tr("Writes exactly the *.EZHex saved in step 1. The program reads the remote first "
                          "and keeps the previous configuration as a backup."));
    reread_ = new QPushButton(tr("3. Read the configuration again"), this);
    reread_->setToolTip(tr("Reads the remote after the write and compares the data with step 1."));
    top->addWidget(read_);
    top->addWidget(write_);
    top->addWidget(reread_);
    layout->addLayout(top);

    auto* bottom = new QHBoxLayout;
    save_ = new QPushButton(tr("Save the report and the journal"), this);
    save_->setToolTip(tr("Writes diagnostics.txt into the folder and copies the program journal next to it."));
    show_ = new QPushButton(tr("Open the folder"), this);
    close_ = new QPushButton(tr("Close"), this);
    bottom->addWidget(save_);
    bottom->addWidget(show_);
    bottom->addStretch(1);
    bottom->addWidget(close_);
    layout->addLayout(bottom);

    connect(read_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::readFirst);
    connect(write_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::writeBack);
    connect(reread_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::readSecond);
    connect(save_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::saveReport);
    connect(show_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::openFolder);
    connect(close_, &QPushButton::clicked, this, &RemoteDiagnosisDialog::reject);
    refresh();
}

RemoteDiagnosisDialog::~RemoteDiagnosisDialog() {
    if (worker_ != nullptr) worker_->wait();
}

void RemoteDiagnosisDialog::reject() {
    if (worker_ == nullptr) QDialog::reject();
}

void RemoteDiagnosisDialog::chooseFolder() {
    const QString folder = QFileDialog::getExistingDirectory(this, tr("Folder for the files"),
                                                             library::lastDialogDir());
    if (folder.isEmpty()) return;
    library::setLastDialogDir(folder);
    folder_->setText(QDir::toNativeSeparators(folder));
    storeReport();
    refresh();
}

bool RemoteDiagnosisDialog::ensureFolder() {
    const QString folder = folder_->text().trimmed();
    if (folder.isEmpty()) {
        status_->setText(tr("Choose a folder for the files first."));
        return false;
    }
    if (!QDir().mkpath(folder)) {
        status_->setText(tr("Could not create the folder %1.").arg(QDir::toNativeSeparators(folder)));
        journal::error(tr("Diagnostics: could not create the folder %1").arg(QDir::toNativeSeparators(folder)));
        return false;
    }
    return true;
}

void RemoteDiagnosisDialog::showStage(transport::Stage stage, qint64 done, qint64 total) {
    using transport::Stage;
    switch (stage) {
    case Stage::Connect: status_->setText(tr("Connecting to the remote…")); break;
    case Stage::Read:
        status_->setText(total == 0 && done > 0 ? tr("Receiving the configuration (%1 KB)…").arg((done + 1023) / 1024)
                                                : tr("Reading the configuration from the remote…"));
        break;
    case Stage::Write: status_->setText(tr("Writing the configuration to the remote…")); break;
    case Stage::Verify: status_->setText(tr("Finishing the write…")); break;
    case Stage::Restart: status_->setText(tr("The remote is restarting and installing the configuration…")); break;
    case Stage::SetTime: status_->setText(tr("Setting the clock…")); break;
    case Stage::Learn: status_->setText(tr("Learning a command…")); break;
    }
    progress_->setRange(0, total > 0 ? 100 : 0);
    progress_->setValue(total > 0 ? static_cast<int>(done * 100 / total) : 0);
}

void RemoteDiagnosisDialog::readFirst() {
    if (worker_ != nullptr || !ensureFolder()) return;
    const QString folder = QDir::toNativeSeparators(folder_->text().trimmed());
    journal::info(tr("Diagnostics: reading the remote, folder %1").arg(folder));
    setBusy(true);
    status_->setText(tr("Connecting to the remote…"));
    progress_->setRange(0, 0);
    const QString path = folder_->text().trimmed();
    const auto progress = [this](transport::Stage stage, std::size_t done, std::size_t total) {
        QMetaObject::invokeMethod(this, [this, stage, done, total] {
            showStage(stage, static_cast<qint64>(done), static_cast<qint64>(total));
        }, Qt::QueuedConnection);
        return true;
    };
    worker_ = QThread::create([this, path, progress] {
        const auto usb = transport::harmonyHidDevices();
        const auto outcome = readAndSave(path, QStringLiteral("before"), 3, progress);
        QMetaObject::invokeMethod(this, [this, outcome, usb, path] {
            report_.usb.clear();
            for (const auto& line : usb) report_.usb << QString::fromStdString(line);
            if (outcome.ok) {
                modelId_ = outcome.modelId;
                firstJson_ = QDir(path).filePath(outcome.jsonName);
                firstEzHex_ = QDir(path).filePath(outcome.ezhexName);
                readDone_ = true;
                report_.identity = outcome.identity;
                report_.files << diagnosis::fileLine(outcome.jsonName, outcome.jsonSize, outcome.jsonSha);
                report_.files << diagnosis::fileLine(outcome.ezhexName, outcome.ezhexSize, outcome.ezhexSha);
                addStep(QStringLiteral("Read configuration (before write)"), true,
                        tr("ok: %1 bytes, %2 s").arg(outcome.payloadSize).arg(outcome.seconds, 0, 'f', 1));
                report_.result = "read ok, write not performed yet";
                status_->setText(tr("Read. Saved:\n%1\n%2\n\nStep 2: write exactly this file back.")
                                     .arg(QDir::toNativeSeparators(firstJson_),
                                          QDir::toNativeSeparators(firstEzHex_)));
                progress_->setRange(0, 100);
                progress_->setValue(100);
            } else {
                addStep(QStringLiteral("Read configuration (before write)"), false, outcome.error);
                report_.result = "read failed";
                status_->setText(tr("Reading failed: %1").arg(outcome.error));
                progress_->setRange(0, 100);
                progress_->setValue(0);
            }
            storeReport();
            refresh();
        }, Qt::QueuedConnection);
    });
    connect(worker_, &QThread::finished, this, [this] {
        worker_->deleteLater();
        worker_ = nullptr;
        refresh();
    });
    worker_->start();
}

void RemoteDiagnosisDialog::writeBack() {
    if (worker_ != nullptr || !readDone_ || !ensureFolder()) return;
    if (firstEzHex_.isEmpty() || !QFileInfo::exists(firstEzHex_)) {
        status_->setText(tr("The file to write is missing. Read the configuration first."));
        return;
    }
    const auto answer = QMessageBox::warning(
        this, tr("Write the same file back"),
        tr("The program will write to the remote exactly the file saved in step 1:\n%1\n\n"
           "The remote will restart when the write finishes. Before writing, the program reads the "
           "remote again and saves the previous configuration in the same folder. Without a successful "
           "read there will be no write.\n\nWrite now?")
            .arg(QDir::toNativeSeparators(firstEzHex_)),
        QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel);
    if (answer != QMessageBox::Yes) return;
    journal::info(tr("Diagnostics: writing the same configuration back to the remote"));
    setBusy(true);
    status_->setText(tr("Connecting to the remote…"));
    progress_->setRange(0, 0);
    const QString path = folder_->text().trimmed();
    const QString modelId = modelId_.isEmpty() ? QStringLiteral("auto") : modelId_;
    const QString file = firstEzHex_;
    const auto progress = [this](transport::Stage stage, std::size_t done, std::size_t total) {
        QMetaObject::invokeMethod(this, [this, stage, done, total] {
            showStage(stage, static_cast<qint64>(done), static_cast<qint64>(total));
        }, Qt::QueuedConnection);
        return true;
    };
    worker_ = QThread::create([this, path, modelId, file, progress] {
        const auto outcome = writeSameFile(path, modelId, file, progress);
        QMetaObject::invokeMethod(this, [this, outcome, path] {
            if (outcome.ok) {
                writeDone_ = true;
                report_.files << diagnosis::fileLine(outcome.backupName, outcome.backupSize, outcome.backupSha);
                addStep(QStringLiteral("Write the same configuration back"), true,
                        tr("ok: %1 s, backup %2").arg(outcome.seconds, 0, 'f', 1).arg(outcome.backupName));
                report_.result = "write ok, re-read not performed yet";
                status_->setText(tr("Written, the remote restarted. The previous configuration is kept: %1\n\n"
                                    "Step 3: read the configuration again and compare.")
                                     .arg(QDir::toNativeSeparators(QDir(path).filePath(outcome.backupName))));
                progress_->setRange(0, 100);
                progress_->setValue(100);
            } else {
                addStep(QStringLiteral("Write the same configuration back"), false, outcome.error);
                report_.result = "write failed";
                status_->setText(tr("Writing failed: %1\nNothing was changed if the remote did not start "
                                    "writing; the folder keeps everything saved so far.")
                                     .arg(outcome.error));
                progress_->setRange(0, 100);
                progress_->setValue(0);
            }
            storeReport();
            refresh();
        }, Qt::QueuedConnection);
    });
    connect(worker_, &QThread::finished, this, [this] {
        worker_->deleteLater();
        worker_ = nullptr;
        refresh();
    });
    worker_->start();
}

void RemoteDiagnosisDialog::readSecond() {
    if (worker_ != nullptr || !readDone_ || !ensureFolder()) return;
    journal::info(tr("Diagnostics: reading the remote again after the write"));
    setBusy(true);
    status_->setText(tr("Waiting for the remote and connecting…"));
    progress_->setRange(0, 0);
    const QString path = folder_->text().trimmed();
    const QString firstJson = firstJson_;
    const auto progress = [this](transport::Stage stage, std::size_t done, std::size_t total) {
        QMetaObject::invokeMethod(this, [this, stage, done, total] {
            showStage(stage, static_cast<qint64>(done), static_cast<qint64>(total));
        }, Qt::QueuedConnection);
        return true;
    };
    worker_ = QThread::create([this, path, firstJson, progress] {
        // После записи пульт перезапускается: ждём до минуты и пробуем снова.
        const auto outcome = readAndSave(path, QStringLiteral("after"), 30, progress);
        if (!outcome.ok) {
            QMetaObject::invokeMethod(this, [this, outcome] {
                addStep(QStringLiteral("Read configuration after write"), false, outcome.error);
                report_.result = "re-read failed";
                status_->setText(tr("Reading after the write failed: %1").arg(outcome.error));
                progress_->setRange(0, 100);
                progress_->setValue(0);
                storeReport();
                refresh();
            }, Qt::QueuedConnection);
            return;
        }
        const QByteArray beforeText = readBytes(firstJson);
        const QByteArray afterText = readBytes(QDir(path).filePath(outcome.jsonName));
        const std::string beforeJson(beforeText.constData(), static_cast<std::size_t>(beforeText.size()));
        const std::string afterJson(afterText.constData(), static_cast<std::size_t>(afterText.size()));
        const auto before = formats::parseRemoteCapture(beforeJson);
        const auto after = formats::parseRemoteCapture(afterJson);
        QString error;
        diagnosis::Match match;
        if (!before) error = labels::errorText(before.error());
        else if (!after) error = labels::errorText(after.error());
        else match = diagnosis::compare(*before, *after);
        QMetaObject::invokeMethod(this, [this, outcome, match, error] {
            if (!error.isEmpty()) {
                addStep(QStringLiteral("Read configuration after write"), false, error);
                report_.result = "re-read comparison failed";
                status_->setText(tr("The second read is saved, but comparing failed: %1").arg(error));
            } else {
                report_.files << diagnosis::fileLine(outcome.jsonName, outcome.jsonSize, outcome.jsonSha);
                report_.files << diagnosis::fileLine(outcome.ezhexName, outcome.ezhexSize, outcome.ezhexSha);
                addStep(QStringLiteral("Read configuration after write"), match.sameData,
                        tr("ok: %1 bytes, %2 s — data %3")
                            .arg(outcome.payloadSize)
                            .arg(outcome.seconds, 0, 'f', 1)
                            .arg(match.sameData ? tr("identical to step 1") : tr("DIFFERENT from step 1")));
                report_.steps.last().result += QStringLiteral("\n") + match.detail; // подробности в отчёт
                report_.result = match.sameData ? "done: the configuration after the write is identical"
                                                : "done: the configuration after the write DIFFERS";
                status_->setText(tr("Done.\n%1\n\nSend the whole folder to the developers: %2")
                                     .arg(match.sameData ? tr("The configuration after the write is identical to step 1.")
                                                         : tr("The configuration after the write DIFFERS from step 1."),
                                          QDir::toNativeSeparators(folder_->text().trimmed())));
                progress_->setRange(0, 100);
                progress_->setValue(100);
            }
            storeReport();
            refresh();
        }, Qt::QueuedConnection);
    });
    connect(worker_, &QThread::finished, this, [this] {
        worker_->deleteLater();
        worker_ = nullptr;
        refresh();
    });
    worker_->start();
}

void RemoteDiagnosisDialog::saveReport() {
    if (!ensureFolder()) return;
    const QString folder = folder_->text().trimmed();
    storeReport();
    // Журнал программы: текущий файл и предыдущий (после ротации).
    const QString journalFile = journal::filePath();
    for (const QString& name : {QStringLiteral("harmony.log"), QStringLiteral("harmony.log.1")}) {
        const QString source = name.endsWith(QStringLiteral(".1")) ? journalFile + QStringLiteral(".1") : journalFile;
        if (!QFileInfo::exists(source)) continue;
        const QString target = QDir(folder).filePath(name);
        if (QFileInfo(target).exists()) QFile::remove(target);
        QFile::copy(source, target);
    }
    status_->setText(tr("Saved: diagnostics.txt, %1 and the program journal.\nSend the whole folder:\n%2")
                         .arg(QStringLiteral("harmony.log"), QDir::toNativeSeparators(folder)));
    journal::info(tr("Diagnostics: the report and the journal are saved in %1").arg(QDir::toNativeSeparators(folder)));
    refresh();
}

void RemoteDiagnosisDialog::openFolder() {
    const QString folder = folder_->text().trimmed();
    if (!QDir(folder).exists()) {
        status_->setText(tr("There is nothing to open yet: the folder will appear after the first step."));
        return;
    }
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void RemoteDiagnosisDialog::setBusy(bool busy) {
    if (!busy) {
        refresh();
        return;
    }
    for (QPushButton* button : {read_, write_, reread_, save_, show_, browse_, close_}) {
        button->setEnabled(false);
    }
    folder_->setEnabled(false);
}

void RemoteDiagnosisDialog::addStep(const QString& name, bool ok, const QString& result) {
    report_.steps.append({QTime::currentTime().toString(QStringLiteral("HH:mm:ss")), name, result, ok});
    if (ok) journal::info(tr("Diagnostics — %1: %2").arg(name, result));
    else journal::error(tr("Diagnostics — %1: %2").arg(name, result));
    storeReport();
}

void RemoteDiagnosisDialog::storeReport() {
    const QString folder = folder_->text().trimmed();
    if (folder.isEmpty()) return;
    if (!QDir().mkpath(folder)) return;
    const QByteArray bytes = diagnosis::text(report_).toUtf8();
    if (!saveBytes(QDir(folder).filePath(QStringLiteral("diagnostics.txt")), bytes)) {
        journal::warning(tr("Diagnostics: could not save diagnostics.txt"));
    }
}

void RemoteDiagnosisDialog::refresh() {
    const bool busy = worker_ != nullptr;
    read_->setEnabled(!busy);
    write_->setEnabled(!busy && readDone_ && !writeDone_);
    reread_->setEnabled(!busy && readDone_);
    save_->setEnabled(!busy);
    show_->setEnabled(!busy);
    browse_->setEnabled(!busy);
    folder_->setEnabled(!busy);
    close_->setEnabled(!busy);
}

} // namespace harmony::app
