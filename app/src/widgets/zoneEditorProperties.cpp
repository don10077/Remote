/**
 * @file zoneEditorProperties.cpp
 * @brief Редактор зон: список зон, свойства выделенной зоны и проверка.
 */

#include "zoneEditorDialog.h"

#include "../modelKeysQt.h"
#include "../modern/remoteView.h"
#include "../remoteResources.h"
#include "../remoteSchema.h"
#include "../zoneEditing.h"

#include "harmony/core/keyVocabulary.h"

#include <QAction>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QCompleter>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSpinBox>
#include <QStringListModel>
#include <QToolButton>

#include "zoneEditorShared.h"

#include <algorithm>
#include <cmath>

namespace harmony::app {

void ZoneEditorDialog::refreshList() {
    const Layer& l = layer();
    zoneList_->blockSignals(true);
    zoneList_->clear();
    for (int i = 0; i < l.current.zones.size(); ++i) {
        const auto zone = l.current.zones[i].toObject();
        // Служебные надписи (Заголовок, Номер страницы, Часы, Батарея) в списке не показываются:
        // их положение и размер настраивает группа «Служебные надписи» на вкладке «Экраны»
        // (решение владельца 08.12.2026 — отдельная регулировка здесь дублировала её).
        if (zone.value("kind").toString() == QLatin1String("ScreenLabel")) continue;
        const QString id = zone.value("id").toString();
        QString caption = id.isEmpty() ? tr("(no id)") : RemoteView::keyName(id);
        if (id == "Home") caption = tr("Home");
        else if (id == "Back") caption = tr("Back");
        else if (id == "Clock") caption = tr("Clock");
        else if (id == "Battery") caption = tr("Battery");
        else if ((id == "Page" || id == "PageLabel") && zone.value("kind") == "ScreenLabel") caption = tr("Page number");
        else if ((id == "Title" || id == "Caption") && zone.value("kind") == "ScreenLabel") caption = tr("Title");
        else if (id.startsWith("Slot")) caption = tr("Tile %1").arg(id.mid(4));
        else if (zone.value("kind") == "ScreenPanel") caption = tr("Screen decoration");
        auto* item = new QListWidgetItem(caption, zoneList_);
        item->setToolTip(id + " · " + zone.value("kind").toString());
        item->setData(Qt::UserRole, i);
    }
    if (l.current.screen) {
        auto* item = new QListWidgetItem(l.body() ? tr("Screen area")
                                         : l.current.ownArea ? tr("Tile area of this screen") : tr("Tile area of all screens"),
                                         zoneList_);
        item->setData(Qt::UserRole, ZoneCanvas::SCREEN_ITEM);
    }
    zoneList_->blockSignals(false);
    syncListSelection();
}

void ZoneEditorDialog::syncListSelection() {
    const auto selection = canvas_->selection();
    zoneList_->blockSignals(true);
    zoneList_->clearSelection();
    for (int row = 0; row < zoneList_->count(); ++row) {
        auto* item = zoneList_->item(row);
        item->setSelected(selection.contains(item->data(Qt::UserRole).toInt()));
    }
    zoneList_->blockSignals(false);
}

void ZoneEditorDialog::refreshProperties() {
    const auto selection = canvas_->selection();
    const bool one = selection.size() == 1;
    const int item = one ? selection.first() : ZoneCanvas::NO_ITEM;
    const bool zone = one && item >= 0;
    const bool anyZone = std::any_of(selection.cbegin(), selection.cend(), [](int i) { return i >= 0; });

    duplicateAction_->setEnabled(anyZone);
    deleteAction_->setEnabled(!selection.isEmpty());
    copyAction_->setEnabled(anyZone);
    selectAllAction_->setEnabled(hasLayer() && !layer().current.zones.isEmpty());
    for (QAction* action : alignActions_) action->setEnabled(selection.size() >= 2);

    selectionHint_->setText(selection.isEmpty()
        ? tr("Select a button on the photo, or click Draw Zone and drag a rectangle.")
        : one ? tr("Drag the zone to move it. Drag its corner handles to resize it. Changes are applied when you save.")
              : tr("Several zones selected. Move them together or use Align selected."));
    actionPanel_->setVisible(zone && !layer().body() &&
        (zoneAt(item).value("kind") == "ScreenKey" || zoneAt(item).value("kind") == "ScreenSide"));
    // Заголовка «Свойства · имя» больше нет (решение владельца 08.12.2026): имя и тип
    // видны в списке зон, дубль под списком убран.
    idEdit_->setEnabled(zone);
    kindBox_->setEnabled(zone);
    radiusBox_->setEnabled(zone);
    geometryForm_->setRowVisible(panelRoleBox_, zone && zoneAt(item).value("kind") == "ScreenPanel");
    for (auto* box : {xBox_, yBox_, wBox_, hBox_}) box->setEnabled(one);
    {
        const QString kind = zone ? zoneAt(item).value("kind").toString("ScreenSlot") : QString();
        coloursGroup_->setVisible(zone && !layer().body() &&
            (kind == "ScreenKey" || kind == "ScreenSide" || kind == "ScreenSlot"));
    }

    const QList<QObject*> widgets{idEdit_, kindBox_, panelRoleBox_, radiusBox_, xBox_, yBox_, wBox_, hBox_, actionBox_, commandBox_, targetBox_, buttonBox_};
    for (QObject* widget : widgets) widget->blockSignals(true);

    idEdit_->clear();
    for (const auto& field : zoneTileFields_) {
        if (field.edit != nullptr) field.edit->clear();
        else field.box->setCurrentIndex(-1);
    }
    kindBox_->clear();
    radiusBox_->setValue(0);
    const QRectF rect = one ? canvas_->itemRect(item) : QRectF();
    xBox_->setValue(rect.x());
    yBox_->setValue(rect.y());
    wBox_->setValue(rect.width());
    hBox_->setValue(rect.height());
    if (zone) {
        const QJsonObject z = zoneAt(item);
        idEdit_->setText(z.value("id").toString());
        const QString kind = z.value("kind").toString();
        if (layer().body()) {
            // Три типа кнопки корпуса (решение владельца 08.12): конкретный вид файла выводится
            // из типа и имени по словарю (правило Р3а, `kindFor()`). Неизвестный вид из чужого
            // файла — пункт «Как в файле: X»: профиль можно открыть, вид не затирается молча.
            const auto typeCaption = [](zoneEditing::BodyType type) {
                switch (type) {
                    case zoneEditing::BodyType::Assignable: return tr("Assignable button");
                    case zoneEditing::BodyType::System: return tr("System button");
                    case zoneEditing::BodyType::Screen: return tr("Screen button");
                }
                return QString();
            };
            for (const auto type : zoneEditing::bodyTypes())
                kindBox_->addItem(typeCaption(type), zoneEditing::bodyTypeData(type));
            if (const auto type = zoneEditing::typeOf(kind)) {
                kindBox_->setCurrentIndex(zoneEditing::bodyTypes().indexOf(*type));
            } else {
                kindBox_->addItem(tr("As in file: %1").arg(kind), QStringLiteral("as-file"));
                kindBox_->setCurrentIndex(kindBox_->count() - 1);
            }
        } else {
            QStringList kinds = zoneEditing::screenKinds();
            if (!kinds.contains(kind)) kinds.append(kind);
            const QHash<QString, QString> captions{
                {"ScreenSlot", tr("Screen tile")}, {"ScreenKey", tr("Screen button")},
                {"ScreenSide", tr("Side cell")}, {"ScreenLabel", tr("Screen label")},
                {"ScreenPanel", tr("Screen panel")}};
            for (const auto& value : kinds)
                kindBox_->addItem(captions.value(value, value), value);
            kindBox_->setCurrentIndex(kinds.indexOf(kind));
        }
        radiusBox_->setValue(z.value("radius").toDouble());
        commandBox_->clear();
        // K5: список команд зоны — клавиши модели; словарь добавляет ядро, когда модели отвечать
        // нечем (ModelKeys::vocabularyFallback).
        for (const auto& key : uiKeyIds(model_))
            commandBox_->addItem(key, key);
        const QString key = z.value("key").toString();
        commandBox_->setCurrentIndex(commandBox_->findData(key));
        if (commandBox_->currentIndex() < 0) commandBox_->setEditText(key);
        targetBox_->clear();
        auto modes = modes_.values();
        modes.sort();
        for (const auto& mode : modes) targetBox_->addItem(RemoteView::screenModeName(mode), mode);
        const QString target = z.value("goto").toString();
        if (!target.isEmpty() && targetBox_->findData(target) < 0) targetBox_->addItem(target, target);
        targetBox_->setCurrentIndex(target.isEmpty() ? 0 : targetBox_->findData(target));
        buttonBox_->clear();
        buttonBox_->addItem(tr("None (touch screen)"), "");
        for (const auto& value : layers_.first().current.zones) {
            const QString id = value.toObject().value("id").toString();
            buttonBox_->addItem(id, id);
        }
        const QString button = z.value("button").toString();
        if (buttonBox_->findData(button) < 0) buttonBox_->addItem(button, button);
        buttonBox_->setCurrentIndex(buttonBox_->findData(button));
        buttonBox_->setEnabled(z.value("kind") == "ScreenSide");
        const QString action = !key.isEmpty() ? "key" : !target.isEmpty() ? "goto" :
            z.value("page").isDouble() ? (z.value("page").toInt() < 0 ? "previous" : "next") :
            z.value("system").toBool() ? "system" : "none";
        actionBox_->setCurrentIndex(actionBox_->findData(action));
        commandBox_->setEnabled(action == "key");
        targetBox_->setEnabled(action == "goto");
        auto* form = qobject_cast<QFormLayout*>(actionPanel_->layout());
        form->setRowVisible(commandBox_, action == "key");
        form->setRowVisible(targetBox_, action == "goto");
        form->setRowVisible(buttonBox_, z.value("kind") == "ScreenSide");
        // Неизвестная роль подложки показывается как есть, чтобы её не потерять незаметно.
        const QString panelRole = z.value("role").toString();
        if (!panelRole.isEmpty() && panelRoleBox_->findData(panelRole) < 0) panelRoleBox_->addItem(panelRole, panelRole);
        panelRoleBox_->setCurrentIndex(panelRole.isEmpty() ? -1 : panelRoleBox_->findData(panelRole));
        refreshContentFields(z);
    } else {
        refreshContentFields({});
    }
    // UI7: поля и подписи источников группы «Плитки» и строка «Подпись» — сюда же.
    refreshTileStyles();

    // UI4: подсказка `id` следует за типом выбранной кнопки корпуса — имена всех видов типа,
    // без повторов. Для экрана и неизвестного вида — прежний список вида `Key`.
    {
        QStringList names;
        if (zone && layer().body()) {
            if (const auto type =
                    zoneEditing::typeOf(zoneAt(item).value(QStringLiteral("kind")).toString()))
                names = zoneEditing::typeKeyNames(*type);
        }
        if (names.isEmpty()) names = dictionaryIdsForKind(harmony::PhysicalKind::Key);
        auto* completer = qobject_cast<QCompleter*>(idEdit_->completer());
        QStringList current;
        if (completer != nullptr) {
            if (const auto* model = qobject_cast<QStringListModel*>(completer->model()))
                current = model->stringList();
        }
        if (current != names) {
            auto* fresh = new QCompleter(names, idEdit_);
            fresh->setCaseSensitivity(Qt::CaseInsensitive);
            idEdit_->setCompleter(fresh);
        }
    }

    for (QObject* widget : widgets) widget->blockSignals(false);
}

void ZoneEditorDialog::refreshContext() {
    // Контур кнопок корпуса нужен только поверх фото; на экране фото нет — контекста нет.
    canvas_->setContext({});
}

void ZoneEditorDialog::refreshCheck() {
    // Две «Проверки» (решение владельца 08.12.2026): корпус и открытый экран. Метки на
    // холсте — у слоя активной верхней вкладки.
    const auto fill = [this](QListWidget* list, QLabel* label, const Layer& l, bool withModelError) {
        list->clear();
        QHash<int, zoneEditing::Issue::Level> marks;
        int errors = 0;
        int warnings = 0;
        for (const auto& issue : issuesOf(l)) {
            const bool error = issue.level == zoneEditing::Issue::Level::Error;
            if (error) ++errors;
            else ++warnings;
            auto* item = new QListWidgetItem((error ? tr("Error: ") : tr("Warning: ")) + issue.text, list);
            item->setForeground(error ? QColor(0xff, 0x4d, 0x4f) : QColor(0xc0, 0x80, 0x00));
            item->setData(Qt::UserRole, issue.zone);
            if (issue.zone >= 0 && (error || !marks.contains(issue.zone))) marks.insert(issue.zone, issue.level);
        }
        QString text = errors + warnings == 0
                           ? tr("Check: no problems")
                           : tr("Check: %1 errors, %2 warnings").arg(errors).arg(warnings);
        // Ошибка, из-за которой загрузчик пропустил этот пульт (только на «Проверке» корпуса).
        if (withModelError)
            if (const QString problem = remoteResources::modelError(model_); !problem.isEmpty())
                text += QStringLiteral("\n\n") + tr("Configuration error of this remote: %1").arg(problem);
        label->setText(text);
        return marks;
    };
    const auto bodyMarks = fill(checkList_, checkLabel_, layers_.front(), true);
    const Layer& screenLayer = hasLayer() && !layer().body() ? layer()
                                                             : layers_.size() > 1 ? layers_[1] : layers_.front();
    const auto screenMarks = fill(screenCheckList_, screenCheckLabel_, screenLayer, false);
    // Метки на холсте — у слоя, который сейчас на холсте: на вкладке «Проверка» это
    // последний выбранный слой («Корпус» или открытый экран).
    const bool bodyOnCanvas = !hasLayer() || layer().body();
    canvas_->setMarks(bodyOnCanvas ? bodyMarks : screenMarks);
}

// ── Правка свойств ────────────────────────────────────────────────────────────

void ZoneEditorDialog::applyRect() {
    const auto selection = canvas_->selection();
    if (!hasLayer() || selection.size() != 1) return;
    const int item = selection.first();
    const QRectF rect(xBox_->value(), yBox_->value(), wBox_->value(), hBox_->value());
    if (!rect.isValid() || rect == canvas_->itemRect(item)) {
        refreshProperties();
        return;
    }
    State after = layer().current;
    ZoneCanvas::setRectIn(after.zones, after.screen, item, rect);
    edit(tr("Edit rectangle"), after, QStringLiteral("rect:") + QString::number(item));
}

void ZoneEditorDialog::applyId() {
    const auto selection = canvas_->selection();
    if (!hasLayer() || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    const QString id = idEdit_->text().trimmed();
    QJsonObject zone = zoneAt(item);
    if (id == zone.value(QStringLiteral("id")).toString()) return;
    zone.insert(QStringLiteral("id"), id);
    // UI4: имя сменилось — для корпуса вид пересчитывается по тому же правилу Р3а, тип прежний.
    // Неизвестный вид («Как в файле: X») не трогается: типа у него нет.
    if (layer().body()) {
        const QString kind = zone.value(QStringLiteral("kind")).toString();
        if (const auto type = zoneEditing::typeOf(kind))
            zone.insert(QStringLiteral("kind"), zoneEditing::kindFor(*type, id, kind));
    }
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change id"), after);
}

void ZoneEditorDialog::applyKind(int index) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || index < 0 || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    const QString typeData = kindBox_->itemData(index).toString();
    QJsonObject zone = zoneAt(item);
    const QString kind = zone.value(QStringLiteral("kind")).toString();
    if (layer().body()) {
        // Тип даёт вид по имени кнопки (правило Р3а); «Как в файле: X» — вид не меняет.
        const auto type = zoneEditing::bodyTypeFromData(typeData);
        if (!type) return;
        const QString computed = zoneEditing::kindFor(*type, idEdit_->text().trimmed(), kind);
        if (computed == kind) return;
        zone.insert(QStringLiteral("kind"), computed);
    } else {
        if (typeData == kind) return;
        zone.insert(QStringLiteral("kind"), typeData);
    }
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change kind"), after);
}

void ZoneEditorDialog::applyRadius(double value) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    QJsonObject zone = zoneAt(item);
    const qreal radius = zoneEditing::round2(value);
    if (zone.value(QStringLiteral("radius")).toDouble() == radius && zone.value(QStringLiteral("radius")).isDouble()) return;
    zone.insert(QStringLiteral("radius"), radius);
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change corner radius"), after, QStringLiteral("radius:") + QString::number(item));
}

void ZoneEditorDialog::applyPanelRole(int index) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || layer().body() || index < 0 || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    QJsonObject zone = zoneAt(item);
    if (zone.value(QStringLiteral("kind")).toString() != QLatin1String("ScreenPanel")) return;
    const QString role = panelRoleBox_->itemData(index).toString();
    if (role == zone.value(QStringLiteral("role")).toString()) return;
    zone.insert(QStringLiteral("role"), role);
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change panel shape"), after);
}

void ZoneEditorDialog::applyZoneField(const QString& key, QLineEdit* input) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || layer().body() || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    QJsonObject zone = zoneAt(item);
    const QString kind = zone.value(QStringLiteral("kind")).toString(QStringLiteral("ScreenSlot"));
    if (kind != QLatin1String("ScreenKey") && kind != QLatin1String("ScreenSide") && kind != QLatin1String("ScreenSlot")) return;
    const QString colour = input->text().trimmed();
    if (key == QLatin1String("image")) {
        // Картинка проверяется тем же правилом, что и на вкладке «Экраны»: sprites/ или
        // remotes/ и существующий файл (V6g).
        const auto value = imageValue(input);
        if (!value) {
            input->setText(zone.value(key).toString());
            return;
        }
        const QString picture = value->isUndefined() ? QString() : value->toString();
        if (picture == zone.value(key).toString()) return;
        if (picture.isEmpty()) zone.remove(key);
        else zone.insert(key, picture);
    } else {
        if (!colour.isEmpty() && !QColor::isValidColorName(colour)) {
            note(tr("Unknown colour. Use a name or #rrggbb."));
            input->setText(zone.value(key).toString());
            return;
        }
        if (colour == zone.value(key).toString()) return;
        if (colour.isEmpty()) zone.remove(key);
        else zone.insert(key, colour);
    }
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change button colour"), after);
}

// ── Содержимое плитки (`V6c`) ──────────────────────────────────────────────────

const ZoneEditorDialog::ContentField* ZoneEditorDialog::fieldFor(const QString& key) const {
    for (const auto& field : contentFields_) {
        if (field.key == key) return &field;
    }
    return nullptr;
}

namespace {

// Экранная ячейка, у которой есть содержимое плитки: значок и текст.
bool isTileCell(const QJsonObject& zone, bool bodyLayer) {
    if (bodyLayer || zone.isEmpty()) return false;
    const QString kind = zone.value("kind").toString(QStringLiteral("ScreenSlot"));
    return kind == QLatin1String("ScreenKey") || kind == QLatin1String("ScreenSide")
        || kind == QLatin1String("ScreenSlot");
}

} // namespace

void ZoneEditorDialog::refreshContentFields(const QJsonObject& zone) {
    const Layer& l = layer();
    const QJsonObject screenObject = l.screen;
    const auto resolved = harmony::app::remoteSchema::resolveCellStyle(zone, screenObject, remote_);
    const bool tile = isTileCell(zone, layer().body());
    const bool screenCell = !layer().body() && !zone.isEmpty();
    const auto caption = [tile](const QString& level) {
        if (level == QLatin1String("cell")) return tr("from this cell");
        if (level == QLatin1String("screen")) return tr("from the screen");
        if (level == QLatin1String("tiles")) return tr("from the remote");
        if (level == QLatin1String("view group")) return tr("from the view group");
        if (level == QLatin1String("fonts")) return tr("from the font group");
        // У подписи без числа размер подбирается по высоте ячейки, у плитки — встроенная доля.
        if (!tile) return tr("fitted to the cell");
        return tr("default");
    };
    const auto word = [&resolved](const QString& key) {
        if (key == QLatin1String("content")) return resolved.content;
        if (key == QLatin1String("iconPosition")) return resolved.iconPosition;
        if (key == QLatin1String("textLines")) return QString::number(resolved.textLines);
        if (key == QLatin1String("textAlign")) {
            if (resolved.textAlign & Qt::AlignLeft) return QStringLiteral("left");
            if (resolved.textAlign & Qt::AlignRight) return QStringLiteral("right");
            return QStringLiteral("center");
        }
        return QString();
    };
    // Размер текста (`V6f`): число данных, иначе правило доли для плитки, иначе подбор
    // по высоте ячейки у подписи — то же число, с которого начинает рендер.
    const QRectF rect = zoneEditing::rectOf(zone);
    const int pixels = resolved.textSize.value_or(
        tile ? resolved.textPixels(std::min(rect.width(), rect.height()))
             : static_cast<int>(std::lround(rect.height() * harmony::app::remoteSchema::kLabelFitFactor)));
    bool anyVisible = false;
    for (const auto& field : contentFields_) {
        const bool show = field.anyScreenCell ? screenCell : tile;
        contentForm_->setRowVisible(field.row, show);
        anyVisible = anyVisible || show;
        const QString level = harmony::app::remoteSchema::styleLevel(zone, screenObject, remote_, field.key);
        field.source->setProperty("styleLevel", level);
        field.source->setText(caption(level));
        if (field.box) {
            field.box->blockSignals(true);
            field.box->setCurrentIndex(field.box->findData(word(field.key)));
            field.box->blockSignals(false);
        } else if (field.number) {
            field.number->blockSignals(true);
            field.number->setValue(resolved.iconSizeFor());
            field.number->blockSignals(false);
        } else if (field.pixels) {
            field.pixels->blockSignals(true);
            field.pixels->setValue(std::clamp(pixels, harmony::app::remoteSchema::kTextSizeMin,
                                              harmony::app::remoteSchema::kTextSizeMax));
            field.pixels->blockSignals(false);
        }
    }
    // UI3: без видимых полей группа не висит пустой — на слое «Корпус» это всегда так.
    contentGroup_->setVisible(anyVisible);
}

void ZoneEditorDialog::applyContentField(const QString& key) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || selection.size() != 1 || selection.first() < 0) return;
    const ContentField* field = fieldFor(key);
    if (field == nullptr) return;
    const int item = selection.first();
    QJsonObject zone = zoneAt(item);
    // `textSize` — общее поле подписи и плитки (`V6f`); остальные поля — только плитка.
    const bool textSizeField = key == QLatin1String("textSize");
    if (!isTileCell(zone, layer().body())
        && !(textSizeField && !layer().body() && !zone.isEmpty()))
        return;

    QString value;
    if (field->box) value = field->box->itemData(field->box->currentIndex()).toString();
    else if (field->pixels) value = QString::number(field->pixels->value());
    else value = QString::number(field->number->value(), 'f', 2);
    if (value.isEmpty()) return;   // пустое значение — не значение (правило каскада)

    const auto current = zone.value(key);
    if (key == QLatin1String("textLines")) {
        if (current.isDouble() && current.toInt() == value.toInt()) return;
        zone.insert(key, value.toInt());
    } else if (key == QLatin1String("iconSize")) {
        const qreal number = zoneEditing::round2(value.toDouble());
        if (current.isDouble() && current.toDouble() == number) return;
        zone.insert(key, number);
    } else if (textSizeField) {
        const int number = value.toInt();
        if (current.isDouble() && current.toInt() == number) return;
        zone.insert(key, number);
    } else {
        if (current.toString() == value) return;
        zone.insert(key, value);
    }
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change tile content"), after, key + QStringLiteral(":") + QString::number(item));
}

void ZoneEditorDialog::resetContentField(const QString& key) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    QJsonObject zone = zoneAt(item);
    const bool textSizeField = key == QLatin1String("textSize");
    if ((!isTileCell(zone, layer().body())
         && !(textSizeField && !layer().body() && !zone.isEmpty()))
        || !zone.contains(key))
        return;
    zone.remove(key);
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Reset tile content"), after, key + QStringLiteral(":") + QString::number(item));
}

// ── Группа «Плитки» на трёх уровнях (UI7, правило Р2) ─────────────────────────

void ZoneEditorDialog::addTileStyleRows(QFormLayout* form, const QString& prefix, TileLevel level,
                                        QList<TileStyleField>& fields) {
    // Имена виджетов — префикс уровня + ключ: три экземпляра одной группы иначе не нашлись
    // бы через findChild без двусмысленности. Уровни экрана и пульта: `screenTileColor`,
    // `remoteTileColor` и т.п.; уровень «Зоны» сохраняет прежние имена (`zoneColor`,
    // `zoneCellImage`, …), чтобы тесты и снимки UI3–UI5 не потеряли поля.
    const auto nameFor = [prefix](const QString& key) {
        if (prefix == QLatin1String("zone")) {
            const QString legacy = zoneEditorDetail::tileFieldName(key);
            if (!legacy.isEmpty()) return legacy;
        }
        if (key == QLatin1String("imageFit")) return prefix + QStringLiteral("Fit");
        QString upper = key;
        upper[0] = upper.at(0).toUpper();
        return prefix + upper;
    };
    const bool zoneLevel = level == TileLevel::Zone;
    // Запись уровня: ячейка → `cell` экрана → `tiles` (правило Р2: уровень задаёт вкладка).
    const auto write = [this, level](const QString& key, const QJsonValue& value) {
        if (level == TileLevel::Zone) applyZoneWord(key, value.isUndefined() ? QString() : value.toString());
        else if (level == TileLevel::Screen) setScreenField({QStringLiteral("cell"), key}, value);
        else setRemoteField({QStringLiteral("tiles"), key}, value);
    };
    const auto apply = [this, write, zoneLevel](const TileStyleField& field) {
        if (field.box != nullptr) {
            write(field.key, QJsonValue(field.box->currentData().toString()));
            return;
        }
        // Уровень «Зоны» пишет через applyZoneField: там проверка цвета и картинки (V6g).
        if (zoneLevel) {
            applyZoneField(field.key, field.edit);
            return;
        }
        const auto value = field.key == QLatin1String("image") ? imageValue(field.edit) : colourValue(field.edit);
        if (!value) return; // не разобрано — не пишем
        write(field.key, *value);
    };
    // Строка поля: значение + «Pick…/Browse…» + подпись источника + «Сбросить» — как у
    // группы «Содержимое»: источник приглушён, «Сбросить» убирает ключ своего уровня.
    const auto addRow = [&](const QString& key, const QString& caption, const QString& tip, bool picture) {
        TileStyleField field;
        field.key = key;
        field.level = level;
        const QString name = nameFor(key);
        field.row = new QWidget(this);
        auto* rowLayout = new QHBoxLayout(field.row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(6);
        if (key == QLatin1String("imageFit")) {
            field.box = new QComboBox(this);
            field.box->setObjectName(name);
            const auto fits = harmony::app::remoteSchema::imageFits();
            const QHash<QString, QString> captions{
                {fits[0], tr("Stretch")}, {fits[1], tr("Contain")}, {fits[2], tr("Cover")}};
            for (const QString& fit : fits) field.box->addItem(captions.value(fit, fit), fit);
            // Копия поля по значению: обработчик живёт после выхода из addRow().
            connect(field.box, qOverload<int>(&QComboBox::activated), this, [field, apply] { apply(field); });
            rowLayout->addWidget(field.box);
        } else {
            field.edit = new QLineEdit(this);
            field.edit->setObjectName(name);
            // Уровень «Зоны» пуст — значит значение берётся с экрана; экран и пульт пустые —
            // значение по каскаду выше своего уровня, поэтому у них просто «default».
            field.edit->setPlaceholderText(picture ? tr("none")
                                                   : zoneLevel ? tr("Screen default")
                                                               : tr("default"));
            field.edit->setToolTip(tip);
            connect(field.edit, &QLineEdit::editingFinished, this, [field, apply] { apply(field); });
            // Ввод цвета сразу виден на превью (E7 п. 3); в файл пишется по завершении ввода.
            if (!picture && !zoneLevel) {
                const QStringList keys{level == TileLevel::Screen ? QStringLiteral("cell") : QStringLiteral("tiles"), key};
                connect(field.edit, &QLineEdit::textChanged, this, [this, level, keys](const QString& text) {
                    if (level == TileLevel::Screen) previewScreenField(keys, text);
                    else previewTiles(keys.last(), text);
                });
            }
            rowLayout->addWidget(field.edit, 1);
            auto* pick = new QPushButton(picture ? tr("Browse…") : tr("Pick…"), this);
            connect(pick, &QPushButton::clicked, this, [this, field, picture, apply] {
                if (picture) {
                    if (browseImage(field.edit)) apply(field);
                    return;
                }
                const QString before = field.edit->text();
                const QColor start(!before.trimmed().isEmpty() ? before.trimmed() : QStringLiteral("#ffffff"));
                QColorDialog dialog(start, this);
                connect(&dialog, &QColorDialog::currentColorChanged, field.edit,
                        [edit = field.edit](const QColor& c) { edit->setText(c.name()); });
                if (dialog.exec() == QDialog::Accepted && dialog.selectedColor().isValid()) {
                    field.edit->setText(dialog.selectedColor().name());
                    apply(field);
                } else {
                    field.edit->setText(before);
                }
            });
            rowLayout->addWidget(pick);
        }
        field.source = new QLabel(this);
        field.source->setObjectName(name + QStringLiteral("Source"));
        field.source->setForegroundRole(QPalette::PlaceholderText);
        field.source->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        field.source->setTextFormat(Qt::PlainText);
        rowLayout->addWidget(field.source, 1);
        field.reset = new QToolButton(this);
        field.reset->setObjectName(name + QStringLiteral("Reset"));
        field.reset->setText(tr("Reset"));
        field.reset->setAutoRaise(true);
        field.reset->setToolTip(zoneLevel
            ? tr("Remove the key from this cell: the value then comes from the screen, the remote, or the default.")
            : tr("Remove the key from this level: the value then comes from the level above or the default."));
        // Уровень «Зоны» меняет ячейку через историю правок (как applyZoneField), а не
        // прямой записью: отмена возвращает прежнее значение.
        if (zoneLevel) {
            connect(field.reset, &QToolButton::clicked, this, [this, field] {
                const auto selection = canvas_->selection();
                if (selection.size() != 1 || selection.first() < 0) return;
                QJsonObject zone = zoneAt(selection.first());
                if (!zone.contains(field.key)) return;
                zone.remove(field.key);
                State after = layer().current;
                after.zones[selection.first()] = zone;
                edit(tr("Reset tile style"), after,
                     field.key + QStringLiteral(":") + QString::number(selection.first()));
            });
        } else {
            connect(field.reset, &QToolButton::clicked, this, [write, key] {
                write(key, QJsonValue(QJsonValue::Undefined));
            });
        }
        rowLayout->addWidget(field.reset);
        form->addRow(caption, field.row);
        fields.append(field);
    };
    addRow(QStringLiteral("color"), tr("Fill colour:"),
           zoneLevel ? tr("Fill colour of this button or tile, like #2a6fdb. Empty: the colour common to the screen.")
                     : tr("Fill colour of the tiles, like #2a6fdb. Empty: the built-in colour."),
           false);
    addRow(QStringLiteral("border"), tr("Border:"),
           zoneLevel ? tr("Border colour of this tile, like #2a6fdb. Empty: the border common to the screen.")
                     : tr("Border colour of the tiles, like #2a6fdb. Empty: the built-in border."),
           false);
    addRow(QStringLiteral("textColor"), tr("Text colour:"),
           tr("Colour of the text on this button or tile. Empty: the colour common to the screen."), false);
    addRow(QStringLiteral("image"), tr("Tile picture:"),
           tr("A tile picture replaces the fill colour and border of this tile."), true);
    addRow(QStringLiteral("imageFit"), tr("Fit picture:"),
           tr("How the tile picture fits the tile: stretch to the tile, contain the whole picture, "
              "or cover, cropping the excess."),
           false);
}

void ZoneEditorDialog::applyZoneWord(const QString& key, const QString& value) {
    const auto selection = canvas_->selection();
    if (!hasLayer() || layer().body() || selection.size() != 1 || selection.first() < 0) return;
    const int item = selection.first();
    QJsonObject zone = zoneAt(item);
    const QString kind = zone.value(QStringLiteral("kind")).toString(QStringLiteral("ScreenSlot"));
    if (kind != QLatin1String("ScreenKey") && kind != QLatin1String("ScreenSide")
        && kind != QLatin1String("ScreenSlot"))
        return;
    if (key == QLatin1String("imageFit")
        && !harmony::app::remoteSchema::imageFits().contains(value))
        return; // слово не из списка значений — не значение
    if (value.isEmpty()) {
        if (!zone.contains(key)) return;
        zone.remove(key);
    } else {
        if (zone.value(key).toString() == value) return;
        zone.insert(key, value);
    }
    State after = layer().current;
    after.zones[item] = zone;
    edit(key == QLatin1String("label") ? tr("Change caption") : tr("Change tile style"), after,
         key + QStringLiteral(":") + QString::number(item));
}

void ZoneEditorDialog::refreshTileStyles() {
    if (!hasLayer()) return;
    const QJsonObject screenObject = layer().body() ? QJsonObject() : layer().screen;
    const auto selection = canvas_->selection();
    const bool one = selection.size() == 1 && selection.first() >= 0;
    const QJsonObject zone = one && !layer().body() && isTileCell(zoneAt(selection.first()), false)
                                ? zoneAt(selection.first())
                                : QJsonObject();
    const auto caption = [](const QString& level) {
        if (level == QLatin1String("cell")) return tr("from this cell");
        if (level == QLatin1String("screen")) return tr("from the screen");
        if (level == QLatin1String("tiles")) return tr("from the remote");
        if (level == QLatin1String("view group")) return tr("from the view group");
        return tr("default");
    };
    // Показываются собственные значения уровня (пусто — ключа нет); подпись говорит,
    // откуда рендер возьмёт значение, если своего нет.
    const auto refreshFields = [this, caption](const QList<TileStyleField>& fields, const QJsonObject& values,
                                               const QJsonObject& cell, const QJsonObject& screen) {
        for (const TileStyleField& field : fields) {
            const QJsonValue value = values.value(field.key);
            const QString level = harmony::app::remoteSchema::styleLevel(cell, screen, remote_, field.key);
            field.source->setProperty("styleLevel", level);
            field.source->setText(caption(level));
            if (field.box != nullptr) {
                field.box->blockSignals(true);
                field.box->setCurrentIndex(value.isString() ? field.box->findData(value.toString()) : -1);
                field.box->blockSignals(false);
            } else {
                field.edit->blockSignals(true);
                field.edit->setText(value.toString());
                field.edit->blockSignals(false);
            }
        }
    };
    refreshFields(zoneTileFields_, zone, zone, screenObject);
    refreshFields(screenTileFields_, screenObject.value(QStringLiteral("cell")).toObject(), {}, screenObject);
    refreshFields(remoteTileFields_, remote_.value(QStringLiteral("tiles")).toObject(), {}, {});
    // «Подпись» (UI7) — только слой экрана: физические кнопки текста не имеют.
    zoneLabel_.row->setVisible(!layer().body());
    zoneLabel_.edit->blockSignals(true);
    zoneLabel_.edit->setText(zone.value(QStringLiteral("label")).toString());
    zoneLabel_.edit->blockSignals(false);
}


void ZoneEditorDialog::applyAction() {
    if (!hasLayer() || layer().body() || canvas_->selection().size() != 1) return;
    const int item = canvas_->selection().first();
    if (item < 0) return;
    auto zone = zoneAt(item);
    if (zone.value("kind") != "ScreenKey" && zone.value("kind") != "ScreenSide") return;
    const auto action = actionBox_->currentData().toString();
    QString key = commandBox_->currentText().trimmed();
    if (commandBox_->currentIndex() >= 0 && key == commandBox_->itemText(commandBox_->currentIndex()))
        key = commandBox_->currentData().toString();
    if (action == "key" && key.isEmpty()) {
        commandBox_->setEnabled(true);
        qobject_cast<QFormLayout*>(actionPanel_->layout())->setRowVisible(commandBox_, true);
        commandBox_->setFocus();
        note(tr("Choose a button for this zone."));
        return;
    }
    if (action == "goto" && targetBox_->currentData().toString().isEmpty()) {
        note(tr("This remote has no screen to open."));
        return;
    }
    for (const auto* field : {"key", "goto", "page", "system"}) zone.remove(field);
    if (action == "key") zone["key"] = key;
    else if (action == "goto") zone["goto"] = targetBox_->currentData().toString();
    else if (action == "previous" || action == "next") zone["page"] = action == "previous" ? -1 : 1;
    else if (action == "system") zone["system"] = true;
    if (zone.value("kind") == "ScreenSide") {
        const QString button = buttonBox_->currentData().toString();
        if (button.isEmpty()) zone.remove("button"); else zone["button"] = button;
    }
    State after = layer().current;
    after.zones[item] = zone;
    edit(tr("Change button action"), after);
}

} // namespace harmony::app
