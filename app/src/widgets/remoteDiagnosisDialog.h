#pragma once

/**
 * @file remoteDiagnosisDialog.h
 * @brief Окно «Диагностика пульта»: снять конфигурацию в двух форматах, записать её же
 *        обратно, снять ещё раз и сложить всё с журналом в одну папку.
 *
 * Запись выполняется только по нажатию кнопки и после подтверждения: окно показывает,
 * какой файл уйдёт на пульт. Перед записью транспорт сам читает пульт и сохраняет
 * резервную копию; если чтение не удалось, записи не будет.
 */

#include "../remoteDiagnosis.h"

#include "harmony/transport/remoteLink.h"

#include <QDialog>

class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QThread;

namespace harmony::app {

/// Диагностический прогон на подключённом пульте.
class RemoteDiagnosisDialog final : public QDialog {
    Q_OBJECT

public:
    explicit RemoteDiagnosisDialog(QWidget* parent = nullptr);
    ~RemoteDiagnosisDialog() override;

    /// Не закрывает окно, пока идёт обмен с пультом.
    void reject() override;

private:
    /// Спрашивает папку для файлов прогона.
    void chooseFolder();
    /// Создаёт папку прогона; false — не удалось (причина в status_).
    bool ensureFolder();
    /// Шаг 1: читает пульт и сохраняет *.remote.json и *.EZHex.
    void readFirst();
    /// Шаг 2: пишет на пульт ровно тот *.EZHex, что снят на шаге 1.
    void writeBack();
    /// Шаг 3: читает пульт снова и сверяет с шагом 1.
    void readSecond();
    /// Сохраняет diagnostics.txt и копии файлов журнала программы.
    void saveReport();
    /// Открывает папку прогона.
    void openFolder();
    /// Блокирует элементы окна на время фоновой операции.
    void setBusy(bool busy);
    /// Показывает этап обмена с пультом.
    void showStage(transport::Stage stage, qint64 done, qint64 total);
    /// Добавляет шаг в отчёт, журнал программы и строку состояния.
    void addStep(const QString& name, bool ok, const QString& result);
    /// Пишет diagnostics.txt в папку прогона (если она уже есть).
    void storeReport();
    /// Обновляет доступность кнопок.
    void refresh();

    QLineEdit* folder_ = nullptr;
    QPushButton* browse_ = nullptr;
    QLabel* status_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* read_ = nullptr;
    QPushButton* write_ = nullptr;
    QPushButton* reread_ = nullptr;
    QPushButton* save_ = nullptr;
    QPushButton* show_ = nullptr;
    QPushButton* close_ = nullptr;
    QThread* worker_ = nullptr;

    diagnosis::Report report_;  ///< Что уже сделано
    QString modelId_;           ///< id модели с пульта (после первого чтения)
    QString firstJson_;         ///< Снятый файл до записи
    QString firstEzHex_;        ///< Контейнер до записи — его и пишем обратно
    bool readDone_ = false;
    bool writeDone_ = false;
};

} // namespace harmony::app
