/**
 * @file startStepsEditor.cpp
 * @brief Вкладка «Действия при запуске» активности.
 */

#include "startStepsEditor.h"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace harmony::app {

namespace {

constexpr int kPauseStep = 100; ///< Шаг поля паузы, мс

} // namespace

StartStepsEditor::StartStepsEditor(const model::RemoteConfig& config, QWidget* parent)
    : QWidget(parent), config_(config) {
    auto* hint = new QLabel(tr("These steps run after the inputs, in order. "
                               "A repeated command is added as several steps."),
                            this);
    hint->setObjectName("pageMeta");
    hint->setWordWrap(true);

    list_ = new QListWidget(this);
    list_->setAlternatingRowColors(true);
    list_->setSelectionMode(QAbstractItemView::SingleSelection);

    auto* addCommandButton = new QPushButton(tr("Add command…"), this);
    auto* addPauseButton = new QPushButton(tr("Add pause…"), this);
    auto* up = new QPushButton(tr("Up"), this);
    auto* down = new QPushButton(tr("Down"), this);
    auto* remove = new QPushButton(tr("Delete step"), this);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(addCommandButton);
    buttons->addWidget(addPauseButton);
    buttons->addStretch(1);
    buttons->addWidget(up);
    buttons->addWidget(down);
    buttons->addWidget(remove);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);
    layout->addWidget(hint);
    layout->addWidget(list_, 1);
    layout->addLayout(buttons);

    connect(addCommandButton, &QPushButton::clicked, this, &StartStepsEditor::addCommand);
    connect(addPauseButton, &QPushButton::clicked, this, [this] {
        bool ok = false;
        const int ms = QInputDialog::getInt(this, tr("Add pause"), tr("Pause, milliseconds:"), 500, 0, 60000,
                                            kPauseStep, &ok);
        if (!ok) {
            return;
        }
        // Пауза — у устройства предыдущего шага (так её пишет Logitech), иначе у первого устройства.
        std::string deviceId;
        if (!steps_.empty()) {
            deviceId = steps_.back().deviceId;
        } else if (!config_.devices.empty()) {
            deviceId = config_.devices.front().id;
        }
        steps_.push_back({deviceId, StateStep::pause(ms)});
        changed_ = true;
        fillList(static_cast<int>(steps_.size()) - 1);
        emit edited();
    });
    connect(up, &QPushButton::clicked, this, [this] {
        const int row = list_->currentRow();
        const int to = row - 1;
        if (row < 0 || to < 0 || to >= static_cast<int>(steps_.size())) {
            return;
        }
        std::swap(steps_[static_cast<std::size_t>(row)], steps_[static_cast<std::size_t>(to)]);
        changed_ = true;
        fillList(to);
        emit edited();
    });
    connect(down, &QPushButton::clicked, this, [this] {
        const int row = list_->currentRow();
        const int to = row + 1;
        if (row < 0 || to >= static_cast<int>(steps_.size())) {
            return;
        }
        std::swap(steps_[static_cast<std::size_t>(row)], steps_[static_cast<std::size_t>(to)]);
        changed_ = true;
        fillList(to);
        emit edited();
    });
    connect(remove, &QPushButton::clicked, this, [this] {
        const int row = list_->currentRow();
        if (row < 0 || row >= static_cast<int>(steps_.size())) {
            return;
        }
        steps_.erase(steps_.begin() + row);
        changed_ = true;
        fillList(std::min(row, static_cast<int>(steps_.size()) - 1));
        emit edited();
    });
}

void StartStepsEditor::setSteps(Macro steps) {
    steps_ = std::move(steps);
    changed_ = false;
    fillList(-1);
}

void StartStepsEditor::setDevices(std::vector<std::string> ids) {
    devices_ = std::move(ids);
    const auto before = steps_.size();
    std::erase_if(steps_, [this](const MacroStep& item) {
        return !item.deviceId.empty() &&
               std::ranges::find(devices_, item.deviceId) == devices_.end();
    });
    if (steps_.size() != before) {
        changed_ = true;
    }
    fillList(-1);
}

void StartStepsEditor::fillList(int select) {
    list_->clear();
    for (const MacroStep& item : steps_) {
        list_->addItem(stepText(item));
    }
    if (select >= 0 && select < list_->count()) {
        list_->setCurrentRow(select);
    }
}

QString StartStepsEditor::stepText(const MacroStep& item) const {
    const model::Device* device = config_.findDevice(item.deviceId);
    const QString name = device != nullptr ? QString::fromStdString(device->displayName())
                                           : QString::fromStdString(item.deviceId);
    const StateStep& step = item.step;
    switch (step.kind) {
    case StateStep::Kind::Command:
        return name + " · " + QString::fromStdString(step.command) +
               (step.hold ? tr(" (hold)") : QString()) +
               (step.durationMs > 0 ? tr(" (held %1 ms)").arg(step.durationMs) : QString());
    case StateStep::Kind::Delay:
        return tr("Pause %1 ms").arg(step.delayMs);
    case StateStep::Kind::SetValue:
        return name + " · " + QString::fromStdString(step.state) + " = " + QString::fromStdString(step.value);
    case StateStep::Kind::Other:
        break;
    }
    return tr("Other step (kept as is)");
}

void StartStepsEditor::addCommand() {
    if (config_.devices.empty()) {
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Add start step"));
    dialog.setMinimumSize(480, 520);

    auto* device = new QComboBox(&dialog);
    for (const auto& item : config_.devices) {
        if (!devices_.empty() && std::ranges::find(devices_, item.id) == devices_.end()) {
            continue;
        }
        device->addItem(QString::fromStdString(item.displayName()), QString::fromStdString(item.id));
    }
    if (device->count() == 0) {
        return;
    }

    auto* filter = new QLineEdit(&dialog);
    filter->setPlaceholderText(tr("Find command…"));
    filter->setClearButtonEnabled(true);
    auto* commands = new QListWidget(&dialog);
    commands->setAlternatingRowColors(true);

    const auto fillCommands = [this, device, commands, filter] {
        const std::string id = device->currentData().toString().toStdString();
        const model::Device* selected = config_.findDevice(id);
        const QString needle = filter->text().trimmed();
        QSignalBlocker blocker(commands);
        commands->clear();
        if (selected == nullptr) {
            return;
        }
        for (const auto& command : selected->commands) {
            const QString name = QString::fromStdString(command.name);
            if (needle.isEmpty() || name.contains(needle, Qt::CaseInsensitive)) {
                commands->addItem(name);
            }
        }
        if (commands->count() > 0) {
            commands->setCurrentRow(0);
        }
    };
    fillCommands();
    connect(device, &QComboBox::currentIndexChanged, &dialog, fillCommands);
    connect(filter, &QLineEdit::textChanged, &dialog, fillCommands);

    auto* hold = new QCheckBox(tr("Hold (long press)"), &dialog);
    hold->setToolTip(tr("The remote sends the learned hold variant of the command."));
    auto* duration = new QSpinBox(&dialog);
    duration->setRange(0, 10000);
    duration->setSingleStep(100);
    duration->setValue(0);
    duration->setSuffix(tr(" ms"));
    duration->setSpecialValueText(tr("as learned"));
    duration->setToolTip(tr("How long the remote holds the command. Logitech's own configurations use "
                            "1–3 seconds for power commands."));
    auto* repeats = new QSpinBox(&dialog);
    repeats->setRange(1, 20);
    repeats->setValue(1);
    repeats->setSuffix(tr(" ×"));
    auto* pause = new QSpinBox(&dialog);
    pause->setRange(0, 60000);
    pause->setSingleStep(kPauseStep);
    pause->setValue(0);
    pause->setSuffix(tr(" ms"));

    auto* form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->addRow(tr("Device:"), device);
    form->addRow(tr("Command:"), filter);
    form->addRow(QString(), commands);
    form->addRow(tr("Press:"), hold);
    form->addRow(tr("Press duration:"), duration);
    form->addRow(tr("Repeat:"), repeats);
    form->addRow(tr("Pause after:"), pause);

    auto* cancel = new QPushButton(tr("Cancel"), &dialog);
    auto* ok = new QPushButton(tr("OK"), &dialog);
    ok->setObjectName("primaryButton");
    ok->setDefault(true);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    buttons->addWidget(cancel);
    buttons->addWidget(ok);

    auto* layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(12);
    layout->addLayout(form, 1);
    layout->addLayout(buttons);

    connect(cancel, &QPushButton::clicked, &dialog, &QDialog::reject);
    connect(ok, &QPushButton::clicked, &dialog, &QDialog::accept);
    if (dialog.exec() != QDialog::Accepted || commands->currentItem() == nullptr) {
        return;
    }

    MacroStep item;
    item.deviceId = device->currentData().toString().toStdString();
    item.step = hold->isChecked() ? StateStep::held(commands->currentItem()->text().toStdString())
                                  : StateStep::press(commands->currentItem()->text().toStdString());
    item.step.durationMs = duration->value();
    const auto first = static_cast<int>(steps_.size());
    const int count = repeats->value();
    for (int i = 0; i < count; ++i) {
        steps_.push_back(item);
    }
    if (pause->value() > 0) {
        steps_.push_back({item.deviceId, StateStep::pause(pause->value())});
    }
    changed_ = true;
    fillList(first);
    emit edited();
}

} // namespace harmony::app
