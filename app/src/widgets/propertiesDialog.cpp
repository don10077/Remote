/**
 * @file propertiesDialog.cpp
 * @brief Окно «Свойства» устройства или активности.
 */

#include "propertiesDialog.h"
#include "../icons.h"
#include "../modern/deviceIcon.h"
#include "../labels.h"
#include "../nameCheck.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontMetrics>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QSpinBox>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cctype>
#include <iterator>
#include <set>

namespace harmony::app {

namespace {

/// Вторая роль ячейки: описание параметра под названием (UI2).
constexpr int kDescriptionRole = Qt::UserRole + 1;

QString qs(std::string_view text) {
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

std::string lowered(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

/// Заголовок раздела на всю ширину таблицы.
void addHeading(QTableWidget* table, const QString& text) {
    const int row = table->rowCount();
    table->insertRow(row);
    auto* item = new QTableWidgetItem(text);
    QFont font = item->font();
    font.setBold(true);
    item->setFont(font);
    item->setFlags(Qt::ItemIsEnabled);
    table->setItem(row, 0, item);
    table->setSpan(row, 0, 1, 2);
}

/**
 * @brief Ячейка таблицы параметров: название плюс описание второй строкой (UI2).
 *
 * `QTableWidgetItem` хранит один шрифт, поэтому две строки рисует делегат: название обычным
 * шрифтом, описание — уменьшенным и полупрозрачным, с обрезкой по ширине (полный текст — во
 * всплывающей подсказке). Строки без описания (заголовки разделов) рисуются как обычно.
 */
class DescriptionDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    /// Шрифт второй строки: на полступени меньше, но не мельче 8pt.
    [[nodiscard]] static QFont detailFont(const QFont& base) {
        QFont font = base;
        if (font.pointSizeF() > 0.0) {
            font.setPointSizeF(std::max(8.0, font.pointSizeF() - 0.5));
        } else if (font.pixelSize() > 0) {
            font.setPixelSize(std::max(9, font.pixelSize() - 1));
        }
        return font;
    }

    [[nodiscard]] QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QSize single = QStyledItemDelegate::sizeHint(option, index);
        if (index.data(kDescriptionRole).toString().isEmpty()) return single;
        const QFontMetricsF detail(detailFont(option.font));
        return {single.width(), single.height() + qRound(detail.height())};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QString description = index.data(kDescriptionRole).toString();
        if (description.isEmpty()) {
            QStyledItemDelegate::paint(painter, option, index);
            return;
        }
        const bool selected = option.state.testFlag(QStyle::State_Selected);
        painter->save();
        painter->fillRect(option.rect, selected ? option.palette.highlight() : option.backgroundBrush.color());
        const QFontMetricsF nameMetrics(option.font);
        const QFontMetricsF detailMetrics(detailFont(option.font));
        const int nameHeight = qRound(nameMetrics.height());
        QRect rect = option.rect.adjusted(6, 0, -6, 0);
        rect.setHeight(nameHeight);
        painter->setPen(selected ? option.palette.highlightedText().color() : option.palette.text().color());
        painter->drawText(rect, Qt::AlignLeft | Qt::AlignVCenter, index.data().toString());
        rect.translate(0, nameHeight);
        painter->setFont(detailFont(option.font));
        painter->setPen(selected ? option.palette.highlightedText().color()
                                 : option.palette.color(QPalette::PlaceholderText));
        painter->drawText(rect, Qt::AlignLeft | Qt::AlignVCenter,
                          detailMetrics.elidedText(description, Qt::ElideRight, rect.width()));
        painter->restore();
    }
};

} // namespace

PropertiesEditor::PropertiesEditor(const ConfigDocument& document, bool activity,
                                   const std::string& id, QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(10);
    auto* hint = new QLabel(tr("The remote changes its behaviour by these settings. Each name has its description "
                               "underneath. “Not set” removes the setting from the file: the remote then uses "
                               "its own default."),
                            this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* table = new QTableWidget(0, 2, this);
    table->setHorizontalHeaderLabels({tr("Setting"), tr("Value")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table->verticalHeader()->hide();
    table->setSelectionMode(QAbstractItemView::NoSelection);
    table->setItemDelegateForColumn(0, new DescriptionDelegate(table));
    if (activity) {
        addSection(table, document, PropertyScope::Activity, id);
    } else {
        addHeading(table, tr("Pauses between presses"));
        addSection(table, document, PropertyScope::DeviceTiming, id);
        addHeading(table, tr("Device"));
        addSection(table, document, PropertyScope::Device, id);
    }
    layout->addWidget(table, 1);
}

PropertiesDialog::PropertiesDialog(const ConfigDocument& document, const std::string& id,
                                   const QString& title, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Properties — %1").arg(title));
    setObjectName("propertiesDialog");
    resize(640, 600);
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(20, 18, 20, 16);
    layout->setSpacing(12);
    auto* tabs = new QTabWidget(this);
    tabs->setObjectName("propertiesTabs");
    auto* general = new QWidget(tabs);
    auto* form = new QFormLayout(general);
    form->setContentsMargins(16, 16, 16, 16);
    form->setVerticalSpacing(10);
    const auto* device = document.model().findDevice(id);
    if (device) original_ = {device->label, device->type, device->manufacturer, device->model};
    name_ = new QLineEdit(qs(original_.label), general);
    if (device) name_->setPlaceholderText(qs(device->displayName()));
    type_ = new QComboBox(general);
    const bool firmwareTypes = document.backend()->capabilities().deviceTypesFromUserXml;
    if (firmwareTypes) {
        for (const auto& type : labels::deviceTypes()) {
            type_->addItem(deviceIcon(QString::fromStdString(type)), labels::deviceType(type), qs(type));
        }
        type_->setToolTip(tr("The remote chooses its built-in icon from the device type."));
    }
    int selected = type_->findData(qs(original_.type));
    if (selected < 0) {
        const auto label = labels::deviceType(original_.type);
        type_->addItem(deviceIcon(QString::fromStdString(original_.type)),
                       firmwareTypes ? QStringLiteral("%1 (%2)").arg(label, qs(original_.type)) : label,
                       qs(original_.type));
        selected = type_->count() - 1;
    }
    type_->setCurrentIndex(selected);
    type_->setEnabled(firmwareTypes);
    manufacturer_ = new QLineEdit(qs(original_.manufacturer), general);
    model_ = new QLineEdit(qs(original_.model), general);
    form->addRow(tr("Name:"), name_);
    auto* nameProblem = new QLabel(tr("Another device already has this name: the remote shows only names."),
                                  general);
    nameProblem->setObjectName("fieldProblem");
    nameProblem->setWordWrap(true);
    nameProblem->hide();
    form->addRow(QString(), nameProblem);
    form->addRow(firmwareTypes ? tr("Type and icon") : tr("Type:"), type_);
    form->addRow(tr("Manufacturer:"), manufacturer_);
    form->addRow(tr("Model:"), model_);
    tabs->addTab(general, tr("Basics"));
    editor_ = new PropertiesEditor(document, false, id, tabs);
    tabs->addTab(editor_, tr("Parameters"));
    layout->addWidget(tabs, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(name_, &QLineEdit::textChanged, this, [this, &document, id, nameProblem, buttons] {
        const auto text = name_->text().trimmed();
        const bool changed = text != qs(original_.label).trimmed();
        const bool taken = changed && deviceNameTaken(document.model(), text, id);
        nameProblem->setVisible(taken);
        buttons->button(QDialogButtonBox::Ok)->setEnabled(!changed || (!text.isEmpty() && !taken));
    });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

void PropertiesEditor::addSection(QTableWidget* table, const ConfigDocument& document, PropertyScope scope,
                                  const std::string& id) {
    const auto present = document.properties(scope, id);
    auto valueIn = [&present](std::string_view name) {
        for (const auto& [key, value] : present) {
            if (key == name) return value;
        }
        return std::string();
    };
    // Сначала известные (в порядке каталога, по разделам), затем те, что есть в файле,
    // но программе не знакомы, — под общим заголовком в конце.
    std::vector<Row> section;
    std::vector<Row> unknown;
    std::set<std::string> known;
    for (const PropertyInfo& info : propertyCatalog()) {
        if (info.scope == scope) {
            section.push_back({scope, std::string(info.name), valueIn(info.name), &info, nullptr});
            known.insert(std::string(info.name));
        }
    }
    for (const auto& [name, value] : present) {
        if (!known.contains(name)) {
            unknown.push_back({scope, name, value, nullptr, nullptr});
        }
    }

    QString currentGroup;
    auto addRow = [&](Row& row) {
        if (row.info != nullptr && !row.info->group.empty()) {
            const QString group = qs(row.info->group);
            if (group != currentGroup) {
                addHeading(table, tr(row.info->group.data()));
                currentGroup = group;
            }
        }
        const int index = table->rowCount();
        table->insertRow(index);
        auto* label = new QTableWidgetItem(row.info != nullptr ? tr(row.info->label.data()) : qs(row.name));
        label->setFlags(Qt::ItemIsEnabled);
        label->setToolTip(row.info != nullptr ? qs(row.name) + "\n\n" + tr(row.info->description.data())
                                              : tr("%1 — not described; edited as text").arg(qs(row.name)));
        // Вторая строка под названием (UI2): описание, а у неописанных и «только для чтения» —
        // что с параметром делать. Подсказка остаётся: в ней имя свойства в файле.
        QString description;
        if (row.info != nullptr && row.info->readOnly) {
            description = tr("Written by the remote itself");
        } else if (row.info != nullptr) {
            description = tr(row.info->description.data());
        } else {
            description = tr("Edited as text");
        }
        if (!description.isEmpty()) {
            label->setData(kDescriptionRole, description);
        }
        table->setItem(index, 0, label);

        const PropertyInfo::Type type = row.info != nullptr ? row.info->type : PropertyInfo::Type::Text;
        if (type == PropertyInfo::Type::Bool) {
            auto* combo = new QComboBox;
            combo->addItem(tr("Not set"), QString());
            combo->addItem(tr("Yes"), "true");
            combo->addItem(tr("No"), "false");
            const std::string value = lowered(row.original);
            combo->setCurrentIndex(value.empty() ? 0 : (value == "true" || value == "1") ? 1 : 2);
            row.editor = combo;
        } else if (type == PropertyInfo::Type::Int) {
            auto* spin = new QSpinBox;
            spin->setRange(row.info->min - 1, row.info->max);
            spin->setSpecialValueText(tr("Not set"));
            bool ok = false;
            const int number = qs(row.original).toInt(&ok);
            spin->setValue(ok ? number : row.info->min - 1);
            row.editor = spin;
        } else if (type == PropertyInfo::Type::Enum) {
            // Список встречавшихся значений, но можно ввести и своё: перечень — не закрытый.
            auto* combo = new QComboBox;
            combo->setEditable(true);
            combo->addItem(QString());
            for (const std::string_view value : row.info->values) {
                combo->addItem(qs(value));
            }
            combo->setCurrentText(qs(row.original));
            row.editor = combo;
        } else {
            auto* edit = new QLineEdit(qs(row.original));
            edit->setPlaceholderText(tr("Not set"));
            row.editor = edit;
        }
        if (row.info != nullptr && row.info->readOnly) {
            row.editor->setEnabled(false);
            row.editor->setToolTip(tr("Written by the remote itself"));
        }
        table->setCellWidget(index, 1, row.editor);
    };
    for (Row& row : section) {
        addRow(row);
        rows_.push_back(row);
    }
    if (!unknown.empty()) {
        addHeading(table, tr("Not described"));
        for (Row& row : unknown) {
            addRow(row);
            rows_.push_back(row);
        }
    }
}

std::string PropertiesEditor::valueOf(const Row& row) {
    if (const auto* spin = qobject_cast<const QSpinBox*>(row.editor)) {
        return spin->value() == spin->minimum() ? std::string() : std::to_string(spin->value());
    }
    if (const auto* combo = qobject_cast<const QComboBox*>(row.editor)) {
        return (combo->isEditable() ? combo->currentText() : combo->currentData().toString()).trimmed().toStdString();
    }
    if (const auto* edit = qobject_cast<const QLineEdit*>(row.editor)) {
        return edit->text().trimmed().toStdString();
    }
    return row.original;
}

std::vector<PropertiesEditor::Change> PropertiesEditor::changes() const {
    std::vector<Change> out;
    for (const Row& row : rows_) {
        if (row.info != nullptr && row.info->readOnly) {
            continue;
        }
        const std::string value = valueOf(row);
        const bool boolean = row.info != nullptr && row.info->type == PropertyInfo::Type::Bool;
        // Логические сравниваются без регистра: «True» в файле и «Да» в окне — одно и то же.
        const bool same = boolean ? lowered(value) == lowered(row.original) ||
                                        (lowered(row.original) == "1" && value == "true") ||
                                        (lowered(row.original) == "0" && value == "false")
                                  : value == row.original;
        if (!same) {
            out.push_back({row.scope, row.name, value});
        }
    }
    return out;
}

std::optional<DeviceDraft> PropertiesDialog::deviceDetailsChange() const {
    const auto editedText = [](const QLineEdit* field, const std::string& original) {
        return field->text() == qs(original) ? original : field->text().trimmed().toStdString();
    };
    DeviceDraft draft{
        .label = editedText(name_, original_.label),
        .type = type_->currentData().toString().toStdString(),
        .manufacturer = editedText(manufacturer_, original_.manufacturer),
        .model = editedText(model_, original_.model),
    };
    if (draft == original_) return std::nullopt;
    return draft;
}

} // namespace harmony::app
