/**
 * @file mainWindowRemote.cpp
 * @brief Операции главного окна с пультом: чтение, резервная копия и запись.
 */
#include "mainWindow.h"
#include "configLibrary.h"
#include "documentSource.h"
#include "labels.h"
#include "modelKeysQt.h"
#include "remoteSession.h"
#include "remoteReadOutcome.h"
#include "widgets/writePreviewDialog.h"
#include "widgets/remoteProfileDialog.h"
#include "widgets/remoteSettingsDialog.h"
#include "appSettings.h"
#include "harmony/core/configDiff.h"
#include "harmony/core/formats/remoteCapture.h"
#include "harmony/core/modelMigrationRun.h"
#include "harmony/core/remoteCatalog.h"
#include "harmony/core/undo/documentEdit.h"
#include "harmony/core/writePolicy.h"
#include "harmony/transport/remoteServices.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QLabel>
#include <QGuiApplication>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTextCursor>
#include <QThread>
#include <QVBoxLayout>
#include <QDir>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSaveFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QDateTime>
#include <QDesktopServices>
#include <QUrl>
#include "journal.h"
#include <QStatusBar>
#include <algorithm>
#include <map>
#include <memory>

namespace harmony::app {

namespace {

/**
 * @brief Второй формат рядом со снятым файлом: сам контейнер (*.EZHex), как его отдаёт пульт.
 *
 * Берётся из того же JSON, что уже сохранён, — два файла не разойдутся. Ошибка не отменяет
 * снятие: *.remote.json уже на диске, а контейнер можно снять ещё раз.
 * @param container Путь готового файла контейнера (имя уже решено вызывающим).
 */
bool saveContainerBeside(const QString& container, const QByteArray& json) {
    const std::string text(json.constData(), static_cast<std::size_t>(json.size()));
    const auto parsed = formats::parseRemoteCapture(text);
    if (!parsed) {
        journal::warning(QObject::tr("Could not read the container for the second format: %1")
                             .arg(labels::errorText(parsed.error())));
        return false;
    }
    const QByteArray bytes(reinterpret_cast<const char*>(parsed->data.data()),
                           static_cast<qsizetype>(parsed->data.size()));
    QSaveFile out(container);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit()) {
        journal::warning(QObject::tr("Could not save the container %1").arg(QDir::toNativeSeparators(container)));
        return false;
    }
    journal::info(QObject::tr("Container saved too: %1 (%2 bytes)")
                      .arg(QDir::toNativeSeparators(container), QString::number(bytes.size())));
    return true;
}

} // namespace

bool MainWindow::remoteReady(const std::function<void()>& retry) {
    if (property("usbRecoveryRunning").toBool()) {
        statusBar()->showMessage(tr("USB connection recovery is still running. Wait for it to finish."), 5000);
        return false;
    }
    if (!remote_->busy()) {
        return true;
    }
    if (remote_->probing()) {
        // Дожидаемся проверки подключения и готовности USB-адаптера, затем выполняем действие.
        pendingRemoteAction_ = retry;
        statusBar()->showMessage(tr("Checking the connection to the remote — continuing in a moment…"), 3000);
    } else {
        statusBar()->showMessage(tr("The remote is busy with another operation. Try again when it finishes."),
                                 6000);
    }
    return false;
}

void MainWindow::startRemoteProgress(const QString& title, const QString& failureTitle) {
    remoteFailureTitle_ = failureTitle;
    progress_ = new GuardedProgressDialog(this);
    progress_->setWindowTitle(title);
    progress_->setLabelText(tr("Connecting to the remote…"));
    progress_->setRange(0, 0);
    progress_->setMinimumDuration(0);
    progress_->setMinimumWidth(420);
    progress_->setAutoClose(false);
    progress_->setAutoReset(false);
    progress_->setWindowModality(Qt::WindowModal);
    connect(progress_, &QProgressDialog::canceled, this, [this] {
        if (progress_ != nullptr && progress_->cancellable()) {
            remote_->cancel();
        }
    });
    progress_->show();
}

void MainWindow::finishRemoteProgress() {
    if (progress_ != nullptr) {
        progress_->deleteLater();
        progress_ = nullptr;
    }
}

void MainWindow::showRemoteProgress(transport::Stage stage, qint64 done, qint64 total) {
    if (progress_ == nullptr) {
        return;
    }
    using transport::Stage;
    QString text;
    bool cancellable = false;
    switch (stage) {
    case Stage::Connect: text = tr("Connecting to the remote…"); break;
    case Stage::Read: text = tr("Reading the configuration from the remote…"); cancellable = true; break;
    case Stage::Write: text = tr("Writing the configuration to the remote…"); cancellable = true; break;
    case Stage::Verify: text = tr("Finishing the write…"); break;
    case Stage::Restart: text = tr("The remote is restarting and installing the configuration — do not "
                                   "disconnect it…"); break;
    case Stage::SetTime: text = tr("Setting the clock…"); break;
    case Stage::Learn: text = tr("Learning a command…"); cancellable = true; break;
    }
    progress_->setLabelText(text);
    // После передачи данных отменять поздно: пульт уже устанавливает конфигурацию.
    progress_->setCancelButtonText(cancellable ? tr("Cancel") : QString());
    progress_->setCancellable(cancellable); // и Esc с крестиком — тоже
    const int scale = total > 0 ? 1000 : 0;
    progress_->setRange(0, scale);
    progress_->setValue(total > 0 ? static_cast<int>(done * 1000 / total) : 0);
}

void MainWindow::readFromRemote() {
    // Открытую конфигурацию чтение не трогает: прочитанное уходит в файл.
    if (!remoteReady([this] { readFromRemote(); })) {
        return;
    }
    // Чтение — сбор сведений: оно не зависит ни от профиля, ни от выбранной целевой модели.
    // Пульт и транспорт определяются по подключённому железу, результат всегда ложится в файл.
    startRemoteProgress(tr("Read from remote"), tr("Reading from the remote failed"));
    remote_->readCapture();
}

void MainWindow::chooseRemote() {
    // Выбор модели работает по уже загруженному каталогу, даже во время фоновой проверки.
    if ((remote_->busy() && !remote_->probing()) || property("usbRecoveryRunning").toBool()) {
        if (!remoteReady([this] { chooseRemote(); })) return;
    }
    RemoteProfileDialog dialog(document_ ? QString::fromStdString(document_->exportTargetRemote()) : selectedRemote_,
                               this, document_ ? &document_->model() : nullptr);
    const int action = dialog.exec();
    if (action == RemoteProfileDialog::Migrate && document_) {
        migrateConfiguration(dialog.selectedRemote());
        return;
    }
    if (action != QDialog::Accepted) return;
    const auto selected = dialog.selectedRemote().toStdString();
    if (document_) {
        if (selected == document_->exportTargetRemote()) return;
        if (!applyEdit(tr("Change target remote"), [&selected](ConfigDocument& document) {
                return document.setExportTargetRemote(selected);
        })) return;
    }
    selectedRemote_ = QString::fromStdString(selected);
    configView_->refresh();
    updateTitle();
    if (usesUsbNet(selectedRemote_.toStdString())) {
        remote_->probe(); // иначе в шапке до следующей проверки (10 с) — надпись про USB HID
    }
}

void MainWindow::migrateConfiguration(const QString& target) {
    applyEdit(tr("Change target remote"), [&target](ConfigDocument& document) {
        return document.setExportTargetRemote(target.toStdString());
    });
    updateTitle();
}

void MainWindow::exportConfiguration() {
    if (!document_) return;
    const auto target = document_->exportTargetRemote();
    const auto profile = profileNamesFor(QString::fromStdString(target));
    std::vector<std::uint8_t> base;
    if (target != document_->targetRemote() || document_->identity().skin < 0) {
        const auto file = QFileDialog::getOpenFileName(this, tr("Target remote configuration"),
            library::lastDialogDir(), tr("Remote backup (*.EZHex *.ezhex *.remote.json)"));
        if (file.isEmpty()) return;
        auto snapshot = ConfigDocument::open(toPath(file));
        if (!snapshot) {
            QMessageBox::warning(this, tr("Export for remote"), labels::errorText(snapshot.error()));
            return;
        }
        auto packed = snapshot->toEzHex(false);
        if (!packed) {
            QMessageBox::warning(this, tr("Export for remote"), labels::errorText(packed.error()));
            return;
        }
        base = std::move(*packed);
    }
    const auto result = prepareRemoteExport({.source = *document_, .targetModel = target,
        .profileKeys = profile.zones, .deviceCells = profile.cells,
        .activityCells = profile.cells, .baseEzHex = base});
    if (!result || !result->ready() || result->package.empty()) {
        QStringList errors;
        if (!result) errors << labels::errorText(result.error());
        else {
            for (const auto& problem : result->problems)
                errors << labels::errorText(problem.what);
            for (const auto& item : result->migrated.report.reported())
                errors << QString::fromStdString(item.name) + ": " +
                    QCoreApplication::translate("core", item.reason.c_str());
        }
        QMessageBox::warning(this, tr("Export for remote"), errors.join('\n'));
        return;
    }
    auto file = QFileDialog::getSaveFileName(this, tr("Export for remote"),
        QDir(library::lastDialogDir()).filePath(QString::fromStdString(document_->name()) +
            "-" + QString::fromStdString(target) + ".EZHex"), tr("Harmony configuration (*.EZHex)"));
    if (file.isEmpty()) return;
    if (library::normalized(file) == library::normalized(fromPath(document_->location()))) {
        QMessageBox::warning(this, tr("Export for remote"), tr("Choose a separate export file."));
        return;
    }
    QSaveFile output(file);
    const auto& bytes = result->package;
    if (!output.open(QIODevice::WriteOnly) ||
        output.write(reinterpret_cast<const char*>(bytes.data()),
                     static_cast<qint64>(bytes.size())) != static_cast<qint64>(bytes.size()) ||
        !output.commit()) {
        QMessageBox::warning(this, tr("Export for remote"), output.errorString());
        return;
    }
    statusBar()->showMessage(tr("Exported to %1").arg(QDir::toNativeSeparators(file)), 8000);
}

void MainWindow::saveCapture(const QByteArray& backup, const QString& modelId, const QString& check) {
    finishRemoteProgress();
    // Имя по умолчанию: Harmony-<модель>-<дата>-<время>.remote.json
    const auto now = QDateTime::currentDateTime();
    const QString name = QString::fromStdString(formats::captureFileName(
        modelId.toStdString(), now.date().year(), now.date().month(), now.date().day(),
        now.time().hour(), now.time().minute()));
    // Сначала автоматическая копия: отмена окна экспорта не теряет прочитанные данные.
    const QString file = QDir(library::backupFolder()).filePath(name);
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(backup) != backup.size() || !out.commit()) {
        QMessageBox::warning(this, tr("Read from remote"), tr("Could not save the file %1").arg(file));
        return;
    }
    journal::info(tr("Remote backup saved: %1").arg(QDir::toNativeSeparators(file)));
    journal::info(tr("File check passed: %1").arg(check));
    // Второй формат — рядом с копией: контейнер (*.EZHex) из того же снимка.
    const QString container = QDir(library::backupFolder()).filePath(
        QFileInfo(file).baseName() + QStringLiteral(".EZHex"));
    saveContainerBeside(container, backup);
    const QString suffix = QString::fromLatin1(formats::kRemoteCaptureExtension);
    QString destination = QFileDialog::getSaveFileName(this, tr("Save remote backup to send"),
        QDir(library::lastDialogDir()).filePath(name), tr("Remote capture (*.remote.json)"));
    if (!destination.isEmpty()) {
        library::setLastDialogDir(QFileInfo(destination).absolutePath());
        if (!destination.endsWith(suffix, Qt::CaseInsensitive)) {
            destination += suffix; // диалог Qt суффикс сам не добавляет
        }
    }
    QString saved = file;
    if (!destination.isEmpty() && QFileInfo(destination).absoluteFilePath() != QFileInfo(file).absoluteFilePath()) {
        QSaveFile exportFile(destination);
        if (!exportFile.open(QIODevice::WriteOnly) || exportFile.write(backup) != backup.size() || !exportFile.commit()) {
            QMessageBox::warning(this, tr("Read from remote"),
                tr("Could not save the file %1\nCopy saved: %2").arg(destination, file));
            return;
        }
        saved = destination;
        // Второй формат — рядом с тем файлом, который тестировщик отправит.
        saveContainerBeside(QFileInfo(destination).absolutePath() + QStringLiteral("/") +
                                QFileInfo(destination).baseName() + QStringLiteral(".EZHex"),
                            backup);
    }
    // I4: галочка пользователя. Решает, что открывается в редакторе, вход `ConfigDocument::open()`
    // (таблица читателей I1) — здесь нет ни списка форматов, ни модели.
    if (settings::openInEditorAfterRead()) {
        openReadResult(saved, check);
        return;
    }
    showSavedCapture(saved, check);
}

// Прочитанное осталось файлом: показать, куда оно легло.
void MainWindow::showSavedCapture(const QString& file, const QString& check) {
    QMessageBox box(QMessageBox::Information, tr("Read from remote"),
        tr("The configuration and remote information are saved in one file. Send this file for analysis.\n\nChecked: %1\n\n%2")
            .arg(check, QDir::toNativeSeparators(file)), QMessageBox::Ok, this);
    auto* folder = box.addButton(tr("Open folder"), QMessageBox::ActionRole);
    box.exec();
    if (box.clickedButton() == folder)
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(file).absolutePath()));
}

// Итог чтения с пульта: вход `ConfigDocument::open()` решает, что может открыться в редакторе
// (таблица читателей I1), `readOutcome()` соединяет этот ответ с галочкой пользователя. Снимок
// место на диске не запоминает — «Сохранить» не должно затереть файл для анализа.
void MainWindow::openReadResult(const QString& file, const QString& check) {
    auto opened = ConfigDocument::open(toPath(file));
    if (readOutcome(opened, settings::openInEditorAfterRead()) != ReadOutcome::OpenInEditor) {
        showSavedCapture(file, check);
        return;
    }
    if (!document_) {
        showDocument(std::move(*opened));
        statusBar()->showMessage(tr("Configuration read from the remote. %1").arg(QDir::toNativeSeparators(file)),
                                 10000);
        return;
    }

    // Открыта конфигурация: заменить её содержимое (с отменой) или открыть прочитанное отдельно.
    QMessageBox box(QMessageBox::Question, tr("Read from remote"), {}, QMessageBox::NoButton, this);
    box.setText(tr("Configuration read from the remote: %1, %2.")
                    .arg(labels::plural(static_cast<qsizetype>(opened->model().devices.size()), "device", "devices"),
                         labels::plural(static_cast<qsizetype>(opened->model().userActivityCount()), "activity", "activities")));
    const QString undoKey = labels::shortcut(QKeySequence::Undo);
    box.setInformativeText(tr("%1\n\n“Replace current” — the contents of “%2” will match the remote; "
                              "“Save” writes them to the same place, undo with %3.\n\n%4")
                               .arg(differenceText(document_->model(), opened->model()),
                                    QString::fromStdString(document_->name()), undoKey,
                                    tr("Copy saved: %1").arg(QDir::toNativeSeparators(file))));
    QPushButton* replace = box.addButton(tr("Replace current"), QMessageBox::AcceptRole);
    QPushButton* separate = box.addButton(tr("Open separately"), QMessageBox::ActionRole);
    box.addButton(QMessageBox::Cancel);
    box.setDefaultButton(replace);
    box.exec();
    if (box.clickedButton() == replace) {
        if (applyEdit(tr("Configuration from the remote"),
                      [&](ConfigDocument& document) { return document.replaceContent(*opened); })) {
            statusBar()->showMessage(
                tr("Contents replaced with the configuration from the remote. Undo — %1.").arg(undoKey),
                10000);
        }
    } else if (box.clickedButton() == separate && confirmDiscard()) {
        showDocument(std::move(*opened));
    }
}

QString MainWindow::differenceText(const model::RemoteConfig& current, const model::RemoteConfig& remote) {
    // Сравнение по именам: что есть только на пульте и что только в открытой конфигурации.
    auto names = [](const auto& items, auto name) {
        QStringList list;
        for (const auto& item : items) {
            list << name(item);
        }
        return list;
    };
    auto deviceName = [](const model::Device& device) { return QString::fromStdString(device.displayName()); };
    auto activityName = [](const model::Activity& activity) { return QString::fromStdString(activity.label); };
    const QStringList currentNames = names(current.devices, deviceName) + names(current.activities, activityName);
    const QStringList remoteNames = names(remote.devices, deviceName) + names(remote.activities, activityName);
    QStringList onlyRemote;
    QStringList onlyCurrent;
    for (const QString& name : remoteNames) {
        if (!currentNames.contains(name)) {
            onlyRemote << name;
        }
    }
    for (const QString& name : currentNames) {
        if (!remoteNames.contains(name)) {
            onlyCurrent << name;
        }
    }
    auto shortList = [](QStringList list) {
        const qsizetype rest = list.size() - 5;
        list = list.mid(0, 5);
        return rest > 0 ? QObject::tr("%1 and %2 more").arg(list.join(", "), QString::number(rest)) : list.join(", ");
    };
    QStringList lines;
    if (!onlyRemote.isEmpty()) {
        lines << tr("Only on the remote: %1.").arg(shortList(onlyRemote));
    }
    if (!onlyCurrent.isEmpty()) {
        lines << tr("Only in the open one: %1.").arg(shortList(onlyCurrent));
    }
    return lines.isEmpty() ? tr("Same devices and activities (buttons and commands may differ).")
                           : lines.join('\n');
}

void MainWindow::writeToRemote() {
    if (!document_ || !remoteReady([this] { writeToRemote(); })) {
        return;
    }
    // Право записи решает ядро (W1) — то же решение, что показывает подсказка кнопки.
    const auto decision = document_->exportTargetRemote() == document_->targetRemote()
        ? harmony::canWriteTo(*document_)
        : harmony::canWriteTo(harmony::modelInfo(document_->exportTargetRemote()));
    if (decision.verdict != harmony::WriteVerdict::Allowed) {
        QMessageBox::warning(this, tr("Write to remote"), labels::writeVerdict(decision.verdict));
        return;
    }
    // Сначала — проверка: с ошибками часть кнопок на пульте молча не сработает.
    auto active = document_->activeConfiguration();
    if (!active) {
        QMessageBox::warning(this, tr("Write to remote"), labels::errorText(active.error()));
        return;
    }
    const auto problems = active->check();
    if (const auto errors = static_cast<qsizetype>(countProblems(problems, Problem::Severity::Error)); errors > 0) {
        const bool fixable = std::ranges::any_of(problems, [](const Problem& p) {
            return p.severity == Problem::Severity::Error && p.fixable();
        });
        QMessageBox box(this);
        box.setWindowTitle(tr("Write to remote"));
        box.setIcon(QMessageBox::Warning);
        box.setText(tr("The configuration has %1: some buttons or steps will not work on the remote.")
                        .arg(labels::plural(errors, "error", "errors")));
        QPushButton* fix = fixable ? box.addButton(tr("Fix and continue"), QMessageBox::AcceptRole) : nullptr;
        QPushButton* show = box.addButton(tr("Show problems"), QMessageBox::ActionRole);
        QPushButton* anyway = box.addButton(tr("Write anyway"), QMessageBox::DestructiveRole);
        box.addButton(QMessageBox::Cancel);
        box.setDefaultButton(fix != nullptr ? fix : show);
        box.exec();
        if (box.clickedButton() == show) {
            showCheck();
            return;
        }
        if (fix != nullptr && box.clickedButton() == fix) {
            applyEdit(tr("Fix all problems"), [](ConfigDocument& document) -> Result<void> {
                auto fixed = document.fixAll();
                return fixed ? Result<void>() : std::unexpected(std::move(fixed.error()));
            });
        } else if (box.clickedButton() != anyway) {
            return;
        }
    }
    // Читаем пульт (это и резервная копия), показываем, что изменится, и только потом пишем.
    startRemoteProgress(tr("Write to remote"), tr("Writing to the remote failed"));
    // Имя копии — по модели документа (U10 п. 2).
    remote_->prepareWrite(library::newBackupFile(selectedRemote_));
}

void MainWindow::backupSaved(const QByteArray& ezhex, const QString& backupFile) {
    finishRemoteProgress();
    if (!document_) {
        return;
    }
    const auto bytes = std::span(reinterpret_cast<const std::uint8_t*>(ezhex.constData()),
                                 static_cast<std::size_t>(ezhex.size()));
    auto current = ConfigDocument::fromEzHex(bytes, "remote");
    // Настройки RF-бластеров — с пульта, как они сейчас: их меняют на самом пульте.
    const auto profile = profileNamesFor(QString::fromStdString(document_->exportTargetRemote()));
    auto exported = prepareRemoteExport({.source = *document_,
        .targetModel = document_->exportTargetRemote(), .profileKeys = profile.zones,
        .deviceCells = profile.cells, .activityCells = profile.cells, .baseEzHex = bytes});
    if (!exported || !exported->ready() || exported->package.empty()) {
        QMessageBox::warning(this, tr("Write to remote"), !exported
            ? labels::errorText(exported.error()) : tr("The export has unresolved problems."));
        return;
    }
    auto prepared = ConfigDocument::fromEzHex(exported->package, "remote");
    if (!prepared) {
        QMessageBox::warning(this, tr("Write to remote"), labels::errorText(prepared.error()));
        return;
    }
    std::vector<ConfigChange> changes;
    if (current) {
        changes = compareConfigurations(*current, *prepared);
    }
    WritePreviewDialog preview(changes, backupFile, this);
    if (preview.exec() != QDialog::Accepted) {
        statusBar()->showMessage(tr("Writing cancelled. The backup is kept: %1")
                                     .arg(QDir::toNativeSeparators(backupFile)),
                                 8000);
        return;
    }
    auto next = prepared->toEzHex(true);
    if (!current) {
        journal::warning(tr("The remote's configuration could not be read: RF blaster settings are written from "
                            "the open configuration"));
    }
    if (!next) {
        QMessageBox::warning(this, tr("Write to remote"), labels::errorText(next.error()));
        return;
    }
    pendingBackup_ = backupFile;
    startRemoteProgress(tr("Writing to remote"), tr("Writing to the remote failed"));
    remote_->writeConfig(std::move(*next), QString()); // копия уже сохранена
}

void MainWindow::remoteWritten(const QString& written) {
    finishRemoteProgress();
    const QString backupFile = written.isEmpty() ? pendingBackup_ : written;
    pendingBackup_.clear();
    QMessageBox::information(this, tr("Write to remote"),
                             tr("Configuration written, remote restarted.<br><br>The remote's previous "
                                "configuration is saved: %1")
                                 .arg(QDir::toNativeSeparators(backupFile)));
}

void MainWindow::showRemoteSettings() {
    auto apply = [this](const QMap<QString, QString>& values) {
        if (!document_) {
            return false;
        }
        const bool applied = applyEdit(tr("Remote settings"), [&values](ConfigDocument& document) -> Result<void> {
            for (auto it = values.cbegin(); it != values.cend(); ++it) {
                if (auto set = document.setRemotePreference(it.key().toStdString(), it.value().toStdString()); !set) {
                    return set;
                }
            }
            return {};
        });
        // Настройки пульта живут в архиве .EZHex; папка хранит только userconfig.
        if (applied && document_->ezhexFile().empty() && document_->hasFolder()) {
            QMessageBox::information(this, tr("Remote settings"),
                                     tr("The settings will be written to the remote with the configuration. "
                                        "A configuration folder does not store them: to keep them, save the "
                                        "configuration as an .EZHex file."));
        }
        return applied;
    };
    RemoteSettingsDialog dialog(document_.get(), apply, this);
    dialog.exec();
}

void MainWindow::showRemoteLog() {
    // Одно окно на программу: закрытое только прячется, повторный вызов читает журнал заново.
    if (remoteLogDialog_ == nullptr) {
        auto* dialog = new QDialog(this);
        remoteLogDialog_ = dialog;
        dialog->setWindowTitle(tr("Remote system log"));
        dialog->resize(900, 600);
        auto* layout = new QVBoxLayout(dialog);
        auto* text = new QPlainTextEdit(dialog);
        text->setReadOnly(true);
        text->setLineWrapMode(QPlainTextEdit::NoWrap);
        text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(text);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
        QPushButton* copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
        QPushButton* save = buttons->addButton(tr("Save…"), QDialogButtonBox::ActionRole);
        copy->setObjectName("remoteLogCopy");
        save->setObjectName("remoteLogSave");
        connect(copy, &QPushButton::clicked, dialog,
                [text] { QGuiApplication::clipboard()->setText(text->toPlainText()); });
        connect(save, &QPushButton::clicked, dialog, [dialog, text] {
            QString file = QFileDialog::getSaveFileName(
                dialog, tr("Save remote log"),
                QDir(library::lastDialogDir())
                    .filePath("harmony-log-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".txt"),
                tr("Text (*.txt)"));
            if (file.isEmpty()) return;
            library::setLastDialogDir(QFileInfo(file).absolutePath());
            if (QFileInfo(file).suffix().isEmpty()) {
                file += QLatin1String(".txt"); // диалог Qt суффикс сам не добавляет
            }
            QSaveFile out(file);
            const QByteArray bytes = text->toPlainText().toUtf8();
            if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit()) {
                QMessageBox::warning(dialog, tr("Save remote log"), tr("Could not save the file %1").arg(file));
            }
        });
        connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::close);
        layout->addWidget(buttons);
    }
    QDialog* dialog = remoteLogDialog_;
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
    if (remoteLogThread_ != nullptr) {
        return; // журнал уже читается: результат придёт в это же окно
    }

    auto* text = dialog->findChild<QPlainTextEdit*>();
    auto* copy = dialog->findChild<QPushButton*>("remoteLogCopy");
    auto* save = dialog->findChild<QPushButton*>("remoteLogSave");
    text->setPlainText(tr("Reading the log from the remote…"));
    copy->setEnabled(false); // пока в окне заглушка, копировать и сохранять нечего
    save->setEnabled(false);

    // Чтение занимает секунды — в потоке окна; closeEvent дожидается его, итог приходит в GUI-поток.
    const std::string host = settings::remoteHost().toStdString();
    auto log = std::make_shared<Result<std::string>>();
    QThread* worker = QThread::create([host, log] { *log = transport::readRemoteLog(host); });
    worker->setParent(this);
    remoteLogThread_ = worker;
    connect(worker, &QThread::finished, this, [this, worker, log] {
        worker->deleteLater();
        remoteLogThread_ = nullptr;
        const bool ok = log->has_value();
        const QString shown = ok ? QString::fromUtf8((*log)->data(), static_cast<qsizetype>((*log)->size()))
                                 : labels::errorText(log->error());
        if (ok) {
            journal::info(QObject::tr("Remote system log read"));
        } else {
            journal::error(QObject::tr("Remote system log: %1").arg(shown));
        }
        if (remoteLogDialog_ == nullptr) {
            return;
        }
        if (auto* view = remoteLogDialog_->findChild<QPlainTextEdit*>()) {
            view->setPlainText(shown);
            view->moveCursor(QTextCursor::End);
        }
        for (const char* name : {"remoteLogCopy", "remoteLogSave"}) {
            if (auto* button = remoteLogDialog_->findChild<QPushButton*>(name)) {
                button->setEnabled(ok);
            }
        }
    });
    worker->start();
}

void MainWindow::remoteFailed(const QString& message, bool cancelled) {
    pendingBackup_.clear();
    // Ошибки обучения показывает окно обучения; здесь — только операции с прогрессом.
    if (progress_ == nullptr) {
        return;
    }
    finishRemoteProgress();
    if (cancelled) {
        statusBar()->showMessage(message, 8000);
        return;
    }
    QMessageBox box(QMessageBox::Warning, remoteFailureTitle_, message, QMessageBox::Close, this);
    QPushButton* help = box.addButton(tr("How to connect…"), QMessageBox::ActionRole);
    box.exec();
    if (box.clickedButton() == help) {
        showConnectionHelp();
    }
}

} // namespace harmony::app
