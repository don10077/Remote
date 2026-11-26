/**
 * @file protocolCommandDialog.cpp
 * @brief Окно «Команда по протоколу».
 */

#include "protocolCommandDialog.h"

#include "../labels.h"
#include "harmony/core/ir/irEncode.h"
#include "learnWizardDialog.h"
#include "../remoteSession.h"
#include "../appSettings.h"
#include <QSignalBlocker>

#include <QComboBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QVBoxLayout>

namespace harmony::app {

namespace {

/// Число из поля: «0x1F», «1Fh» или десятичное; nullopt — не число.
std::optional<std::uint32_t> parseNumber(const QString& text) {
    QString value = text.trimmed();
    bool ok = false;
    std::uint32_t number = 0;
    if (value.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        number = value.mid(2).toUInt(&ok, 16);
    } else if (value.endsWith(QLatin1Char('h'), Qt::CaseInsensitive)) {
        number = value.chopped(1).toUInt(&ok, 16);
    } else {
        number = value.toUInt(&ok, 10);
    }
    return ok ? std::optional(number) : std::nullopt;
}

/// «0x04»: цифр — по разрядности протокола.
QString hex(std::uint64_t value, int bits) {
    return QStringLiteral("0x") +
           QString::number(value, 16).rightJustified((bits + 3) / 4, QLatin1Char('0')).toUpper();
}

/// @return Число в HEX, разложенное на биты в требуемом порядке, или пустой массив при ошибке.
std::vector<bool> hexBits(QStringView text, std::size_t count, bool lsbFirst) {
    text = text.trimmed();
    if (text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        text = text.mid(2);
    }
    bool ok = false;
    const auto value = text.toULongLong(&ok, 16);
    if (!ok || count == 0 || count > 64 || (count < 64 && value >> count != 0)) {
        return {};
    }
    std::vector<bool> bits;
    for (std::size_t i = 0; i < count; ++i) {
        bits.push_back(((value >> (lsbFirst ? i : count - 1 - i)) & 1) != 0);
    }
    return bits;
}

/// @param decoded Сигнал, биты которого показываются в порядке передачи.
/// @return HEX с количеством битов, например «0x4BB6F00F (32)».
QString orderedBits(const ir::IrDecoded& decoded) {
    return QString::fromStdString(ir::bitsToHex(decoded.bits)) +
           QStringLiteral(" (%1)").arg(decoded.bits.size());
}

} // namespace

ProtocolCommandDialog::ProtocolCommandDialog(const QString& deviceName, const QStringList& existing,
                                             const QString& name,
                                             const std::optional<ir::IrDecoded>& initial,
                                             QWidget* parent, RemoteSession* session)
    : QDialog(parent), session_(session), existing_(existing) {
    setWindowTitle(tr("Manual command"));
    setMinimumWidth(580);

    auto* title = new QLabel(tr("Manual command — “%1”").arg(deviceName), this);
    title->setObjectName("pageTitle");
    title->setWordWrap(true);
    name_ = new QComboBox(this);
    name_->setObjectName("commandName");
    name_->setEditable(true);
    name_->setInsertPolicy(QComboBox::NoInsert);
    QStringList names = standardCommandNames();
    for (const QString& own : existing_) {
        if (!names.contains(own)) {
            names << own;
        }
    }
    for (const QString& item : names) {
        name_->addItem(existing_.contains(item) ? tr("%1  (exists — replace)").arg(item) : item,
                       item);
    }
    if (!name.isEmpty()) {
        name_->setCurrentIndex(name_->findData(name));
        if (name_->currentIndex() < 0) name_->setEditText(name);
    } else {
        name_->setCurrentIndex(-1);
        name_->setEditText({});
    }

    protocol_ = new QComboBox(this);
    protocol_->setObjectName("commandProtocol");
    for (const auto& protocol : ir::encodableProtocols()) {
        protocol_->addItem(labels::protocol(protocol.name), QString::fromStdString(protocol.name));
    }
    address_ = new QLineEdit(this);
    address_->setObjectName("commandAddress");
    address_->setPlaceholderText(QStringLiteral("0x04"));
    command_ = new QLineEdit(this);
    command_->setObjectName("commandCode");
    command_->setPlaceholderText(QStringLiteral("0x08"));
    auto* form = new QFormLayout;
    form->setVerticalSpacing(8);
    form->addRow(tr("Name:"), name_);
    form->addRow(tr("Protocol:"), protocol_);
    form->addRow(tr("Address:"), address_);
    form->addRow(tr("Command:"), command_);
    raw_ = new QLineEdit(this);
    raw_->setObjectName("commandRaw");
    raw_->setPlaceholderText("0xF708FB04");
    bits_ = new QLineEdit(this);
    bits_->setObjectName("commandBits");
    bits_->setPlaceholderText(QStringLiteral("0x20DF10EF (32)"));
    bits_->setToolTip(tr("Enter hexadecimal bits in transmission order or a sequence of 0 and 1."));
    form->addRow(tr("Data (IRremote):"), raw_);
    form->addRow(tr("Bits in order:"), bits_);
    read_ = new QPushButton(tr("Read from remote…"), this);
    read_->setEnabled(session != nullptr);
    form->addRow({}, read_);
    connect(read_, &QPushButton::clicked, this, [this] {
        if (listening_) { session_->cancel(); return; }
        if (session_->busy()) {
            result_->setText(tr("The remote is busy. Try again when the current operation finishes."));
            return;
        }
        listening_ = true;
        captured_.reset();
        rebuild();
        read_->setText(tr("Cancel reading"));
        result_->setText(tr("Press the button on the original remote."));
        session_->learn(settings::learnTimeout());
    });
    if (session) {
        connect(session, &RemoteSession::learnFinished, this, [this](const ir::IrSignal& signal) {
            if (!listening_) return;
            listening_ = false;
            read_->setText(tr("Read from remote…"));
            const auto decoded = ir::decode(signal);
            // Не оставляем поля предыдущей команды под новым нераспознанным сигналом.
            const QSignalBlocker protocolBlock(protocol_);
            protocol_->setCurrentIndex(decoded ? protocol_->findData(QString::fromStdString(
                decoded->protocol == "RC5X" ? "RC5" : decoded->protocol)) : -1);
            input_ = Input::AddressCommand;
            showValues(decoded ? &*decoded : nullptr);
            captured_ = signal;
            rebuild();
        });
        connect(session, &RemoteSession::failed, this, [this](const QString& message, bool) {
            if (!listening_) return;
            listening_ = false;
            read_->setText(tr("Read from remote…"));
            rebuild();
            result_->setText(message);
        });
    }
    result_ = new QLabel(this);
    result_->setObjectName("commandStatus");
    result_->setWordWrap(true);
    result_->setTextInteractionFlags(Qt::TextSelectableByMouse);

    saveNext_ = new QPushButton(tr("Save and next"), this);
    saveNext_->setObjectName("commandSaveNext");
    saveNext_->setToolTip(
        tr("Save and enter the next command (the command code is increased by one)"));
    auto* close = new QPushButton(tr("Close"), this);
    save_ = new QPushButton(tr("Save"), this);
    save_->setObjectName("primaryButton");
    save_->setDefault(true);
    auto* buttons = new QHBoxLayout;
    buttons->addWidget(saveNext_);
    buttons->addStretch(1);
    buttons->addWidget(close);
    buttons->addWidget(save_);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 20, 24, 18);
    layout->setSpacing(10);
    layout->addWidget(title);
    layout->addLayout(form);
    layout->addWidget(result_);
    layout->addLayout(buttons);

    // Начальные значения: распознанное в сигнале (у правки) или протокол других команд.
    if (initial) {
        const int index = protocol_->findData(QString::fromStdString(
            initial->protocol == "RC5X" ? std::string("RC5") : initial->protocol));
        if (index >= 0) {
            protocol_->setCurrentIndex(index);
            const auto& info = ir::encodableProtocols()[static_cast<std::size_t>(index)];
            address_->setText(hex(initial->address, info.addressBits));
            if (!name.isEmpty()) {
                command_->setText(hex(initial->command, info.commandBits));
            }
        }
    }

    const auto edited = [this](Input source) {
        input_ = source;
        captured_.reset();
        rebuild();
    };
    connect(raw_, &QLineEdit::textChanged, this, [edited] { edited(Input::RawData); });
    connect(bits_, &QLineEdit::textChanged, this, [edited] { edited(Input::OrderedBits); });
    connect(bits_, &QLineEdit::editingFinished, this, [this] {
        if (input_ == Input::OrderedBits && signal_) {
            if (const auto decoded = ir::decode(*signal_)) {
                const QSignalBlocker blocker(bits_);
                bits_->setText(orderedBits(*decoded));
            }
        }
    });
    connect(protocol_, &QComboBox::currentIndexChanged, this, [this] { captured_.reset(); rebuild(); });
    connect(address_, &QLineEdit::textChanged, this, [edited] { edited(Input::AddressCommand); });
    connect(command_, &QLineEdit::textChanged, this, [edited] { edited(Input::AddressCommand); });
    connect(name_, &QComboBox::currentTextChanged, this, &ProtocolCommandDialog::rebuild);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    connect(save_, &QPushButton::clicked, this, [this] { save(false); });
    connect(saveNext_, &QPushButton::clicked, this, [this] { save(true); });
    rebuild();
}

ProtocolCommandDialog::~ProtocolCommandDialog() {
    if (listening_) session_->cancel();
}

QString ProtocolCommandDialog::commandName() const {
    // Пункт списка «Имя (есть — заменить)» — имя в данных; введённое руками — как есть.
    const int index = name_->currentIndex();
    if (index >= 0 && name_->itemText(index) == name_->currentText()) {
        return name_->itemData(index).toString();
    }
    return name_->currentText().trimmed();
}

void ProtocolCommandDialog::rebuild() {
    signal_.reset();
    if (captured_) {
        result_->setText(tr("Signal captured from the remote."));
        save_->setEnabled(!listening_ && !commandName().isEmpty());
        saveNext_->setEnabled(false);
        return;
    }
    if (protocol_->currentIndex() < 0) {
        result_->setText(tr("Choose a protocol."));
        showValues(nullptr, input_);
        save_->setEnabled(false);
        saveNext_->setEnabled(false);
        return;
    }
    const auto& info = ir::encodableProtocols()[static_cast<std::size_t>(protocol_->currentIndex())];
    QString problem;
    ir::IrDecoded values;
    if (input_ == Input::AddressCommand) {
        const auto address = parseNumber(address_->text());
        const auto command = parseNumber(command_->text());
        if (!address || !command) {
            if (!address_->text().isEmpty() || !command_->text().isEmpty()) {
                problem = tr("Enter the address and the command.");
            }
        } else if (auto signal = ir::encode(info.name, *address, *command); signal) {
            if (auto decoded = ir::decode(*signal)) {
                values = std::move(*decoded);
            }
            values.protocol = info.name;
            values.address = *address;
            values.command = *command;
            signal_ = std::move(*signal);
        } else {
            problem = labels::errorText(signal.error());
        }
    } else {
        std::vector<bool> inputBits;
        const auto sample = ir::encode(info.name, 0, 0);
        const auto shape = sample ? ir::decode(*sample) : std::nullopt;
        if (input_ == Input::RawData) {
            if (shape) {
                inputBits = hexBits(raw_->text(), shape->bits.size(), shape->lsbFirst);
            }
            if (inputBits.empty()) {
                problem = tr("Enter hexadecimal IRremote data for the selected protocol.");
            }
        } else {
            const QString text = bits_->text().trimmed();
            static const QRegularExpression format(QStringLiteral(R"(^(0x[0-9a-f]+)\s*(?:\(([0-9]+)\))?$)"),
                                                   QRegularExpression::CaseInsensitiveOption);
            if (const auto match = format.match(text); shape && match.hasMatch()) {
                const auto count = static_cast<qsizetype>(shape->bits.size());
                if (match.capturedView(2).isEmpty() || match.capturedView(2).toLongLong() == count) {
                    inputBits = hexBits(match.capturedView(1), shape->bits.size(), false);
                }
                if (inputBits.empty()) {
                    problem = tr("The selected protocol requires %1 bits.").arg(count);
                }
            } else {
                for (const QChar ch : text) {
                    if (ch.isSpace()) continue;
                    if (ch != '0' && ch != '1') {
                        problem = bits_->toolTip();
                        break;
                    }
                    inputBits.push_back(ch == '1');
                }
            }
        }
        if (problem.isEmpty()) {
            if (auto signal = ir::encodeBits(info.name, inputBits, &values); signal) signal_ = std::move(*signal);
            else problem = labels::errorText(signal.error());
        }
    }
    if (signal_) {
        protocolName_ = QString::fromStdString(values.protocol);
        addressValue_ = values.address;
        commandValue_ = values.command;
    }
    showValues(signal_ ? &values : nullptr, input_);
    result_->setText(problem);
    const bool ready = !listening_ && signal_.has_value() && !commandName().isEmpty();
    save_->setEnabled(ready);
    saveNext_->setEnabled(ready);
}

void ProtocolCommandDialog::showValues(const ir::IrDecoded* decoded, std::optional<Input> preserve) {
    const QSignalBlocker addressBlock(address_), commandBlock(command_), rawBlock(raw_), bitsBlock(bits_);
    const int index = protocol_->currentIndex();
    const auto* info = index >= 0 ? &ir::encodableProtocols()[static_cast<std::size_t>(index)] : nullptr;
    if (preserve != Input::AddressCommand) {
        address_->setText(decoded ? hex(decoded->address, info ? info->addressBits : 0) : QString());
        command_->setText(decoded ? hex(decoded->command, info ? info->commandBits : 0) : QString());
    }
    if (preserve != Input::RawData) {
        raw_->setText(decoded ? QString::fromStdString(decoded->rawData()) : QString());
    }
    if (preserve != Input::OrderedBits) {
        bits_->setText(decoded && !decoded->bits.empty() ? orderedBits(*decoded) : QString());
    }
}

void ProtocolCommandDialog::save(bool next) {
    const QString name = commandName();
    if (captured_ && !name.isEmpty() && !listening_) {
        emit signalReady(name, *captured_);
        accept();
        return;
    }
    if (!signal_ || name.isEmpty() || listening_) {
        return;
    }
    emit commandReady(name, protocolName_, addressValue_, commandValue_);
    if (!existing_.contains(name)) {
        existing_ << name;
        const int index = name_->findData(name);
        if (index >= 0) {
            name_->setItemText(index, tr("%1  (exists — replace)").arg(name));
        }
    }
    if (!next) {
        accept();
        return;
    }
    // Следующая: имя — следующее по списку, код — на единицу больше.
    {
        const QSignalBlocker addressBlock(address_), commandBlock(command_);
        const auto& info =
            ir::encodableProtocols()[static_cast<std::size_t>(protocol_->currentIndex())];
        input_ = Input::AddressCommand;
        address_->setText(hex(addressValue_, info.addressBits));
        command_->setText(hex(commandValue_ + 1, info.commandBits));
    }
    const int index = name_->findData(name);
    if (index >= 0 && index + 1 < name_->count()) {
        name_->setCurrentIndex(index + 1);
    } else {
        name_->setEditText({});
    }
    rebuild();
    const QString problem = result_->text();
    result_->setText(tr("“%1” saved. Enter the next command.").arg(name) +
                     (problem.isEmpty() ? QString() : QLatin1Char('\n') + problem));
    command_->setFocus();
    command_->selectAll();
}

} // namespace harmony::app
