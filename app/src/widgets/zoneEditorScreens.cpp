/**
 * @file zoneEditorScreens.cpp
 * @brief Редактор зон: экраны модели — список, сетка плиток, служебные элементы, новый экран.
 */

#include "zoneEditorDialog.h"
#include "zoneEditorShared.h"

#include "../modern/remoteView.h"
#include "../remoteSchema.h"
#include "../zoneEditing.h"

#include <QCheckBox>
#include <QSpinBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QIcon>
#include <QMessageBox>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>

#include <algorithm>
#include <cmath>

namespace harmony::app {

using namespace zoneEditorDetail;

namespace {

/// Миниатюра экрана для списка: тёмный экран и сетка плиток cols×rows.
QIcon screenIcon(const QSize& grid) {
    const QSize size(18, 26);
    QPixmap pixmap(size);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#0f141b")));
    painter.drawRoundedRect(QRectF(0.5, 0.5, size.width() - 1, size.height() - 1), 3, 3);
    painter.setBrush(QColor(QStringLiteral("#4f8bff")));
    const int cols = std::clamp(grid.width(), 1, 12);
    const int rows = std::clamp(grid.height(), 1, 12);
    const QRectF area(3, 4, size.width() - 6, size.height() - 8);
    constexpr qreal gap = 1.5;
    const qreal width = (area.width() - gap * (cols - 1)) / cols;
    const qreal height = (area.height() - gap * (rows - 1)) / rows;
    for (int row = 0; row < rows; ++row)
        for (int col = 0; col < cols; ++col)
            painter.drawRoundedRect(QRectF(area.left() + col * (width + gap), area.top() + row * (height + gap),
                                           std::max<qreal>(width, 1), std::max<qreal>(height, 1)),
                                    1, 1);
    painter.end();
    return QIcon(pixmap);
}

/**
 * @brief Прямоугольник зоны номер `index` в раскладке cols×rows (по рядам, слева направо) внутри области `area`.
 * @param gap Зазор между зонами и от краёв области, в единицах `ref`.
 */
QRectF gridCell(int index, int cols, int rows, const QRectF& area, qreal gap) {
    const qreal width = (area.width() - gap * (cols + 1)) / cols;
    const qreal height = (area.height() - gap * (rows + 1)) / rows;
    return {area.left() + gap + (index % cols) * (width + gap),
            area.top() + gap + (index / cols) * (height + gap), width, height};
}

/// Служебный элемент `item` есть среди ячеек экрана.
bool hasService(const QJsonArray& zones, const ServiceItem& item) {
    return std::any_of(zones.begin(), zones.end(), [&item](const QJsonValue& value) {
        const QJsonObject zone = value.toObject();
        return zone.value(QStringLiteral("kind")).toString() == QLatin1String("ScreenLabel") &&
               item.ids.contains(zone.value(QStringLiteral("id")).toString());
    });
}

} // namespace

// ── Экраны модели ─────────────────────────────────────────────────────────────

void ZoneEditorDialog::refreshScreens() {
    const bool onScreen = hasLayer() && !layer().body();
    {
        QSignalBlocker block(screenList_);
        screenList_->clear();
        for (int i = 1; i < layers_.size(); ++i) {
            const Layer& l = layers_[i];
            // Строка-карточка: миниатюра сетки плиток, название и число плиток.
            const auto tiles = std::count_if(l.current.zones.begin(), l.current.zones.end(),
                                             [](const QJsonValue& value) { return isSlot(value.toObject()); });
            auto* item = new QListWidgetItem(
                screenIcon(slotGrid(l.current.zones)),
                l.draft ? tr("New screen (not created yet)")
                        : tr("%1 · tiles: %2").arg(RemoteView::screenModeName(l.key)).arg(tiles),
                screenList_);
            item->setToolTip(l.key);
        }
        screenList_->setIconSize(QSize(18, 26));
        screenList_->setCurrentRow(onScreen ? current_ - 1 : -1); // на корпусе строка не выбрана: щелчок вернёт к экрану
        // Список ровно по числу экранов (не больше шести строк, дальше своя прокрутка).
        // +4 на строку — зазор между карточками из modern.qss (margin-bottom у ::item).
        const int rowHeight = screenList_->count() > 0 ? screenList_->sizeHintForRow(0) : screenList_->fontMetrics().height() + 8;
        const int rows = std::clamp(static_cast<int>(screenList_->count()), 1, 6);
        screenList_->setFixedHeight(rows * (rowHeight + 4) + 2 * screenList_->frameWidth() + 4);
    }
    // Настройки экрана доступны, пока на холсте экран, а не корпус.
    if (onScreen) {
        const QSize grid = slotGrid(layer().current.zones);
        QSignalBlocker blockCols(arrangeColsBox_);
        QSignalBlocker blockRows(arrangeRowsBox_);
        QSignalBlocker blockGap(gapBox_);
        arrangeColsBox_->setValue(grid.width());
        arrangeRowsBox_->setValue(grid.height());
        gapBox_->setValue(layer().current.gap);
    }
    // Группы настроек экрана включены, пока на холсте экран, а не корпус (UI5); поля группы
    // «Экран» (роль черновика) включаются ниже поштучно — отключённый родитель детей отключает.
    for (QGroupBox* group : screenGroups_) group->setEnabled(onScreen);
    {
        // Зона плиток есть только у экрана с плитками.
        QSignalBlocker block(ownAreaCheck_);
        const bool hasArea = onScreen && layer().current.screen.has_value();
        ownAreaCheck_->setEnabled(hasArea);
        ownAreaCheck_->setChecked(hasArea && layer().current.ownArea);
    }
    // UI6 п. 2: состояние флажков «своя шапка/подвал» выводится из наличия ключей экрана и из
    // намерения (bandIntent_): постановка флажка ключа не создаёт (решение владельца 08.12),
    // а перечитывание модели после каждой записи поля иначе сняло бы только что поставленный флажок.
    const QString layerKey = hasLayer() ? layer().key : QString();
    QSet<QString>& intent = bandIntent_[layerKey];
    {
        const auto hasBand = [this, onScreen](const QString& band) {
            if (!onScreen) return false;
            // Флажок отражает только собственные ключи экрана (`regions`): полоса v1 в
            // `background` своей шапкой/подвалом экрана не считается — рендер читает её всё
            // равно как последний уровень каскада, а поля показывают её значение.
            const QJsonObject screenJson = layer().screen;
            return screenJson.value(QStringLiteral("regions")).toObject().contains(band);
        };
        QSignalBlocker blockHeader(ownHeaderCheck_);
        QSignalBlocker blockFooter(ownFooterCheck_);
        ownHeaderCheck_->setChecked(hasBand(QStringLiteral("header")) || intent.contains(QStringLiteral("header")));
        ownFooterCheck_->setChecked(hasBand(QStringLiteral("footer")) || intent.contains(QStringLiteral("footer")));
    }
    // Единственный чекбокс группы открывает её настройки (решение владельца 08.12.2026):
    // «своя шапка» поставлена — поля видны, снят — группа свёрнута.
    if (auto* g = qobject_cast<AccordionGroup*>(findChild<QGroupBox*>(QStringLiteral("zoneHeaderGroup"))))
        g->setExpanded(ownHeaderCheck_->isChecked());
    if (auto* g = qobject_cast<AccordionGroup*>(findChild<QGroupBox*>(QStringLiteral("zoneFooterGroup"))))
        g->setExpanded(ownFooterCheck_->isChecked());
    refreshBandFields();
    refreshScopeGroups(); // общие шапка/подвал/плитки прячутся, когда у экрана свои
    const bool draft = onScreen && layer().draft;
    bool hasDraft = false;
    for (const Layer& l : layers_) hasDraft = hasDraft || l.draft;
    updateRoleChoices();
    removeScreenButton_->setEnabled(onScreen && !draft);
    // Черновик один: сначала создать или отменить его. Все экраны уже есть: добавлять нечего.
    addScreenButton_->setEnabled(!hasDraft && roleBox_->count() > 0);
    roleBox_->setEnabled(draft);
    draftPanel_->setVisible(draft);
    screenRoleGroup_->setVisible(draft); // тип и «Создать» нужны только новому экрану
    {
        QSignalBlocker blockRole(roleBox_);
        const int role = onScreen ? roleBox_->findData(layer().role) : -1;
        if (role >= 0) roleBox_->setCurrentIndex(role);
    }

    // Поля оформления открытого экрана — как в profile.json; пустое поле — значение по умолчанию.
    const QJsonObject screen = onScreen ? layer().screen : QJsonObject();
    const auto fill = [&screen](QLineEdit* field, const QStringList& keys) {
        QSignalBlocker block(field);
        field->setText(valueAt(screen, keys).toString());
    };
    fill(backgroundColorEdit_, {QStringLiteral("background"), QStringLiteral("color")});
    fill(backgroundImageEdit_, {QStringLiteral("background"), QStringLiteral("image")});
    // UI6: шапка и подвал — по каскаду `screen.regions` → `display.regions` → `background` (v1),
    // как их читает рендер (`screenRegions()`); при снятом флажке поле показывает значение
    // с пульта и отключено (refreshBandFields()).
    const auto cascade = [this, onScreen](const QStringList& path) -> QJsonValue {
        if (!onScreen) return QJsonValue();
        const QJsonValue own = valueAt(layer().screen, QStringList{QStringLiteral("regions")} + path);
        if (!own.isUndefined()) return own;
        const QJsonValue common =
            valueAt(remote_, QStringList{QStringLiteral("display"), QStringLiteral("regions")} + path);
        if (!common.isUndefined()) return common;
        return valueAt(layer().screen, QStringList{QStringLiteral("background")} + path);
    };
    qreal bandHeights[2] = {0, 0};
    const auto bandZones = {std::pair{headerHeightBox_, "header"}, std::pair{footerHeightBox_, "footer"}};
    // Обход по ссылкам: у std::initializer_list в libstdc++ GCC 16 нет operator[].
    int bandIndex = 0;
    for (const auto& band : bandZones) {
        const QString zone = QLatin1String(band.second);
        QLineEdit* colorField = band.first == headerHeightBox_ ? headerColorEdit_ : footerColorEdit_;
        QSignalBlocker blockColor(colorField);
        colorField->setText(cascade({zone, QStringLiteral("color")}).toString());
        QDoubleSpinBox* box = band.first;
        QSignalBlocker block(box);
        bandHeights[bandIndex] = cascade({zone, QStringLiteral("height")}).toDouble();
        box->setValue(bandHeights[bandIndex]);
        ++bandIndex;
    }
    // Линии шапки и подвала на холсте — только на экране; высоты по каскаду.
    canvas_->setBackgroundBands(onScreen, bandHeights[0], bandHeights[1]);
    {
        QSignalBlocker blockHeader(headerImageEdit_);
        QSignalBlocker blockFooter(footerImageEdit_);
        headerImageEdit_->setText(cascade({QStringLiteral("header"), QStringLiteral("image")}).toString());
        footerImageEdit_->setText(cascade({QStringLiteral("footer"), QStringLiteral("image")}).toString());
    }
    fill(panelColorEdit_, {QStringLiteral("panel"), QStringLiteral("color")});
    fill(panelTextEdit_, {QStringLiteral("panel"), QStringLiteral("text")});
    {
        QSignalBlocker block(centerLastRowCheck_);
        centerLastRowCheck_->setChecked(screen.value(QStringLiteral("centerLastRow")).toBool());
    }
    // Служебные надписи общие для пульта: их флажки и поля обновляет refreshServices()
    // (вкладка «Пульт»), при смене экрана их состояние не меняется.

    // Что из оформления перекрыто картинками: поле есть, но на экране его не видно.
    QStringList hints;
    // Те же правила, что у отрисовки: явное background.glass, иначе — нет картинки и нет зон фона.
    const QJsonObject background = screen.value(QStringLiteral("background")).toObject();
    const bool hasZones = background.contains(QStringLiteral("header")) || background.contains(QStringLiteral("footer"));
    const bool glass = onScreen && !screen.value(QStringLiteral("compose")).toBool() &&
                       (background.contains(QStringLiteral("glass"))
                            ? background.value(QStringLiteral("glass")).toBool()
                            : !background.contains(QStringLiteral("image")) && !hasZones);
    if (glass)
        hints.append(tr("Without a background picture the screen keeps the default header and footer: "
                        "the title, page, clock and battery are always drawn there."));
    if (screen.value(QStringLiteral("compose")).toBool()) {
        hints.append(tr("This screen is built from pictures: its background, panels and buttons are drawn on them, "
                        "so the background colour, background picture and panel colour are not visible."));
    } else if (!valueAt(screen, {QStringLiteral("background"), QStringLiteral("image")}).toString().isEmpty()) {
        hints.append(tr("The background picture covers the background colour."));
    }
    if (!valueAt(screen, {QStringLiteral("cell"), QStringLiteral("image")}).toString().isEmpty())
        hints.append(tr("The tile picture replaces the tile colour and border of the remote."));
    screenHint_->setText(hints.join(QLatin1Char(' ')));
    screenHint_->setVisible(!hints.isEmpty());
    // UI7: поля группы «Плитки» экрана (`cell` экрана) и подписи источников — в конце,
    // чтобы refreshTileStyles() перезаписал значения, заполненные выше.
    refreshTileStyles();
    // Служебные надписи — по открытому экрану: флажки и поля положения пересчитываются
    // при смене слоя (настройка по-экранно, решение владельца 08.12.2026).
    refreshServices();
    updateScreenSections();
}

void ZoneEditorDialog::showScreenSection(int index) {
    if (index < 0 || index >= screenPages_.size()) return;
    sectionIndex_ = index;
    for (int i = 0; i < screenPages_.size(); ++i) {
        screenPages_[i]->setVisible(i == index);
        QSignalBlocker block(sectionButtons_[i]);
        sectionButtons_[i]->setChecked(i == index);
    }
}

void ZoneEditorDialog::updateScreenSections() {
    if (sectionButtons_.isEmpty() || canvas_ == nullptr) return;
    // На вкладке «Ячейка» остались только индивидуальные подписи.
    const auto selection = canvas_->selection();
    const bool cell = hasLayer() && !layer().body() && selection.size() == 1 && selection.first() >= 0
        && zoneAt(selection.first()).value("kind") != "ScreenPanel";
    sectionButtons_.last()->setVisible(cell);
    if (!cell && sectionIndex_ == static_cast<int>(sectionButtons_.size()) - 1) showScreenSection(0);
}

QStringList ZoneEditorDialog::tileStyleKeys() const {
    QStringList keys;
    for (const auto& field : screenTileFields_) keys.append(field.key);
    for (const auto& field : contentFields_)
        if (field.level == TileLevel::Screen) keys.append(field.key);
    // Старые профили используют text как синоним textColor.
    keys.append("text");
    keys.append("shadow");
    return keys;
}

bool ZoneEditorDialog::hasOwnTileStyle() const {
    if (!hasLayer() || layer().body()) return false;
    const auto cell = layer().screen.value("cell").toObject();
    for (const auto& key : tileStyleKeys())
        if (cell.contains(key)) return true;
    return false;
}

void ZoneEditorDialog::toggleOwnTiles(bool on) {
    if (writing_ || !hasLayer() || layer().body()) return;
    const QString layerKey = layer().key;
    if (on) {
        // Постановка флажка ключей не создаёт: поля открываются, ключ появится при первой правке.
        ownTilesIntent_.insert(layerKey);
        refreshScopeGroups();
        return;
    }
    ownTilesIntent_.remove(layerKey);
    // Снятие флажка убирает свои ключи вида плиток: экран снова берёт общий вид пульта.
    // Одна отменяемая запись на все ключи (как «Своя шапка», UI6).
    const QJsonObject cell = layer().screen.value(QStringLiteral("cell")).toObject();
    QList<RegionChange> before;
    QList<RegionChange> after;
    for (const auto& key : tileStyleKeys()) {
        if (!cell.contains(key)) continue;
        const QStringList keys{QStringLiteral("cell"), key};
        before.append(RegionChange{keys, cell.value(key)});
        after.append(RegionChange{keys, QJsonValue(QJsonValue::Undefined)});
    }
    if (before.isEmpty()) {
        refreshScopeGroups();
        return;
    }
    if (layer().draft) { // черновик живёт только в редакторе: файл не трогаем
        for (const RegionChange& change : after) setScreenField(change.keys, change.value);
        refreshScopeGroups();
        return;
    }
    undo_.push(new RegionCommand(this, layer().layout, before, after, tr("Common tile look")));
}

void ZoneEditorDialog::refreshScopeGroups() {
    // Окно ещё собирается: не все карточки созданы.
    if (ownTilesCheck_ == nullptr || screenTilesGroup_ == nullptr || remoteTilesGroup_ == nullptr ||
        remoteHeaderGroup_ == nullptr || remoteFooterGroup_ == nullptr || ownHeaderCheck_ == nullptr ||
        ownFooterCheck_ == nullptr)
        return;
    // Как у области плиток: общее или своё. Показаны поля того уровня, который правится;
    // общие шапка и подвал пульта видны, пока у экрана своих нет.
    const bool onScreen = hasLayer() && !layer().body();
    const bool own = onScreen && (hasOwnTileStyle() || ownTilesIntent_.contains(layer().key));
    {
        QSignalBlocker block(ownTilesCheck_);
        ownTilesCheck_->setChecked(own);
    }
    screenTilesGroup_->setVisible(own);
    remoteTilesGroup_->setVisible(!own);
    remoteHeaderGroup_->setVisible(!(onScreen && ownHeaderCheck_->isChecked()));
    remoteFooterGroup_->setVisible(!(onScreen && ownFooterCheck_->isChecked()));
}

void ZoneEditorDialog::applyGrid() {
    if (!hasLayer() || layer().body()) return;
    const int cols = arrangeColsBox_->value();
    const int rows = arrangeRowsBox_->value();
    const qreal gap = zoneEditing::round2(gapBox_->value());
    // editingFinished приходит и без правки (уход фокуса): тогда плитки не трогаем.
    const QSize grid = slotGrid(layer().current.zones);
    if (cols == grid.width() && rows == grid.height() && gap == layer().current.gap) return;
    arrange(cols, rows, gap, gap != layer().current.gap ? tr("Change tile gap") : tr("Change tile grid"),
            QStringLiteral("grid"));
}

void ZoneEditorDialog::arrange(int cols, int rows, qreal gap, const QString& text, const QString& mergeKey) {
    if (!hasLayer() || layer().body()) return;
    const State& now = layer().current;
    // Плитки ложатся в зону плиток; без неё — туда, где они сейчас, а у экрана без плиток — на весь экран.
    const QRectF area = now.screen.value_or(tilesBounds(now.zones, now.gap).value_or(QRectF(QPointF(0, 0), layer().ref)));
    edit(text, laidOut(now, cols, rows, gap, area), mergeKey);
    refreshScreens();
}

ZoneEditorDialog::State ZoneEditorDialog::laidOut(const State& state, int cols, int rows, qreal gap,
                                                  const QRectF& area) const {
    State after = state;
    const int count = cols * rows;
    // Плитки в порядке следования; лишние убираются с конца, недостающие добавляются. Служебные зоны не трогаем.
    QList<int> tiles;
    for (int i = 0; i < after.zones.size(); ++i)
        if (isSlot(after.zones[i].toObject())) tiles.append(i);
    for (int k = static_cast<int>(tiles.size()) - 1; k >= count; --k) after.zones.removeAt(tiles[k]);
    if (tiles.size() > count) tiles.resize(count);
    for (int k = 0; k < count; ++k) {
        QJsonObject zone;
        if (k < tiles.size()) {
            zone = after.zones[tiles[k]].toObject(); // id, действие и прочие свойства сохраняются
        } else {
            zone.insert(QStringLiteral("id"), uniqueId(QStringLiteral("Slot%1").arg(k + 1), idsOf(after.zones)));
            zone.insert(QStringLiteral("kind"), QStringLiteral("ScreenSlot"));
            zone.insert(QStringLiteral("radius"), 6);
        }
        zoneEditing::setRect(zone, gridCell(k, cols, rows, area, gap));
        if (k < tiles.size()) after.zones[tiles[k]] = zone; else after.zones.append(zone);
    }
    after.gap = gap;
    return after;
}

std::optional<QRectF> ZoneEditorDialog::commonArea(bool original, int skip) const {
    for (int i = 1; i < layers_.size(); ++i) {
        const Layer& l = layers_[i];
        if (i == skip || l.draft) continue;
        const State& state = original ? l.original : l.current;
        if (!state.ownArea && state.screen) return state.screen;
    }
    return std::nullopt;
}

void ZoneEditorDialog::setOwnArea(bool on) {
    if (!hasLayer() || layer().body() || !layer().current.screen) return;
    State after = layer().current;
    if (after.ownArea == on) return;
    after.ownArea = on;
    // Снова общая: экран берёт зону остальных экранов (плитки ложатся в неё); других нет — его зона и есть общая.
    if (!on)
        if (const auto shared = commonArea(false, current_)) after.screen = shared;
    edit(on ? tr("Own tile area for this screen") : tr("Common tile area"), after);
}

void ZoneEditorDialog::setServiceScreen(int index, bool on) {
    if (index < 0 || index >= serviceItems().size()) return;
    // Настройка по-экранно (решение владельца 08.12.2026): флажок трогает только открытый экран.
    if (!hasLayer() || layer().body() || layer().draft) return;
    const ServiceItem& item = serviceItems()[index];
    State after = layer().current;
    if (on == hasService(after.zones, item)) return;
    if (on) {
        QJsonObject zone;
        zone.insert(QStringLiteral("id"), item.ids.first());
        zoneEditing::setRect(zone, QRectF(item.place.x() * layer().ref.width(), item.place.y() * layer().ref.height(),
                                          item.place.width() * layer().ref.width(),
                                          item.place.height() * layer().ref.height()));
        zone.insert(QStringLiteral("radius"), 0);
        zone.insert(QStringLiteral("kind"), QStringLiteral("ScreenLabel"));
        after.zones.append(zone);
    } else {
        for (qsizetype k = after.zones.size() - 1; k >= 0; --k) {
            const QJsonObject zone = after.zones[k].toObject();
            if (zone.value(QStringLiteral("kind")).toString() == QLatin1String("ScreenLabel") &&
                item.ids.contains(zone.value(QStringLiteral("id")).toString()))
                after.zones.removeAt(k);
        }
    }
    const QString text = on ? tr("Show %1 on this screen").arg(tr(item.title))
                            : tr("Hide %1 on this screen").arg(tr(item.title));
    edit(text, after);
    canvas_->setSelection({}); // выделение могло стоять на снятой ячейке
    note(text);
    refreshServices();
}

void ZoneEditorDialog::setServicePlace(int index) {
    if (index < 0 || index >= serviceControls_.size()) return;
    if (!hasLayer() || layer().body() || layer().draft) return;
    const ServiceItem& item = serviceItems()[index];
    const ServiceControls& controls = serviceControls_[index];
    if (!controls.check->isChecked()) return;
    // Поля — единицы `ref` открытого экрана: пересчёта между экранами больше нет.
    const QRectF rect(controls.x->value(), controls.y->value(), controls.w->value(), controls.h->value());
    State after = layer().current;
    bool changed = false;
    for (qsizetype k = 0; k < after.zones.size(); ++k) {
        const QJsonObject zone = after.zones[k].toObject();
        if (zone.value(QStringLiteral("kind")).toString() == QLatin1String("ScreenLabel") &&
            item.ids.contains(zone.value(QStringLiteral("id")).toString())) {
            QJsonObject moved = zone;
            zoneEditing::setRect(moved, rect);
            after.zones[k] = moved;
            changed = true;
        }
    }
    if (!changed) {
        // На экране надписи ещё нет: флажок включён — добавляем её на заданном месте.
        QJsonObject zone;
        zone.insert(QStringLiteral("id"), item.ids.first());
        zoneEditing::setRect(zone, rect);
        zone.insert(QStringLiteral("radius"), 0);
        zone.insert(QStringLiteral("kind"), QStringLiteral("ScreenLabel"));
        after.zones.append(zone);
    }
    edit(tr("Move %1").arg(tr(item.title)), after, QStringLiteral("servicePlace%1").arg(index));
    refreshServices();
}

void ZoneEditorDialog::setServiceSize(int index) {
    if (index < 0 || index >= serviceControls_.size()) return;
    if (!hasLayer() || layer().body() || layer().draft) return;
    const ServiceItem& item = serviceItems()[index];
    const ServiceControls& controls = serviceControls_[index];
    if (!controls.check->isChecked()) return;
    const int pixels = controls.size->value();
    State after = layer().current;
    bool changed = false;
    for (qsizetype k = 0; k < after.zones.size(); ++k) {
        const QJsonObject zone = after.zones[k].toObject();
        if (zone.value(QStringLiteral("kind")).toString() == QLatin1String("ScreenLabel") &&
            item.ids.contains(zone.value(QStringLiteral("id")).toString())) {
            QJsonObject sized = zone;
            if (pixels > 0) sized.insert(QStringLiteral("textSize"), pixels);
            else sized.remove(QStringLiteral("textSize")); // авто: общий `fonts` пульта
            after.zones[k] = sized;
            changed = true;
        }
    }
    if (!changed) { // надписи на экране нет или ключ уже снят — поле всё равно к эффективному
        refreshServices();
        return;
    }
    const QString text = pixels > 0 ? tr("Text size %1 for %2").arg(pixels).arg(tr(item.title))
                                    : tr("Auto text size for %1").arg(tr(item.title));
    edit(text, after, QStringLiteral("serviceSize%1").arg(index));
    note(text);
    refreshServices();
}

void ZoneEditorDialog::applyServicesToAll() {
    // П. 2.4 (владелец 08.12.2026): положения/размеры служебных надписей задаются сразу для
    // всех экранов одной кнопкой; исключения остаются — их правят на конкретном экране.
    // Прямоугольники пересчитываются под `ref` каждого экрана, одна отмена — на весь набор.
    if (!hasLayer() || layer().body() || layer().draft) return;
    const QSizeF from = layer().ref;
    if (from.isEmpty()) return;
    QList<LayerChange> changes;
    for (int i = 1; i < layers_.size(); ++i) {
        Layer& l = layers_[i];
        if (l.draft || i == current_) continue;
        State after = l.current;
        for (int s = 0; s < serviceControls_.size() && s < serviceItems().size(); ++s) {
            const ServiceItem& item = serviceItems()[s];
            const ServiceControls& c = serviceControls_[s];
            for (qsizetype k = after.zones.size() - 1; k >= 0; --k) {
                const QJsonObject zone = after.zones[k].toObject();
                if (zone.value(QStringLiteral("kind")).toString() == QLatin1String("ScreenLabel") &&
                    item.ids.contains(zone.value(QStringLiteral("id")).toString()))
                    after.zones.removeAt(k);
            }
            if (!c.check->isChecked()) continue;
            const qreal sx = l.ref.width() / from.width();
            const qreal sy = l.ref.height() / from.height();
            QJsonObject zone;
            zone.insert(QStringLiteral("id"), item.ids.first());
            zoneEditing::setRect(zone, QRectF(c.x->value() * sx, c.y->value() * sy,
                                              c.w->value() * sx, c.h->value() * sy));
            zone.insert(QStringLiteral("radius"), 0);
            zone.insert(QStringLiteral("kind"), QStringLiteral("ScreenLabel"));
            if (c.size->value() > 0) zone.insert(QStringLiteral("textSize"), c.size->value());
            after.zones.append(zone);
        }
        if (after == l.current) continue;
        changes.append({l.key, l.current, after});
    }
    if (changes.isEmpty()) {
        note(tr("All screens already have the same labels"));
        return;
    }
    editLayers(tr("Service labels on all screens"), changes);
    note(tr("Service labels applied to all screens"));
    refreshServices();
}

void ZoneEditorDialog::refreshServices() {
    // Флажки и поля — по открытом экрану; на корпусе группа выключена, поля показывают
    // первый экран, чтобы в отключённых полях было что показать.
    const Layer* source = nullptr;
    if (hasLayer() && !layer().body()) source = &layer();
    else
        for (const Layer& l : layers_)
            if (!l.body() && !l.draft) {
                source = &l;
                break;
            }
    for (int i = 0; i < serviceControls_.size() && i < serviceItems().size(); ++i) {
        const ServiceItem& item = serviceItems()[i];
        ServiceControls& controls = serviceControls_[i];
        bool found = false;
        QRectF rect;
        int size = 0;
        QJsonObject cellJson;
        if (source != nullptr) {
            found = hasService(source->current.zones, item);
            if (found) {
                for (const auto& value : source->current.zones) {
                    const QJsonObject cell = value.toObject();
                    if (cell.value(QStringLiteral("kind")).toString() == QLatin1String("ScreenLabel") &&
                        item.ids.contains(cell.value(QStringLiteral("id")).toString())) {
                        rect = zoneEditing::rectOf(cell);
                        size = static_cast<int>(cell.value(QStringLiteral("textSize")).toDouble());
                        cellJson = cell;
                        break;
                    }
                }
            } else {
                rect = QRectF(item.place.x() * source->ref.width(), item.place.y() * source->ref.height(),
                              item.place.width() * source->ref.width(), item.place.height() * source->ref.height());
            }
        }
        QSignalBlocker blockCheck(controls.check);
        controls.check->setChecked(found);
        QSignalBlocker blockX(controls.x);
        QSignalBlocker blockY(controls.y);
        QSignalBlocker blockW(controls.w);
        QSignalBlocker blockH(controls.h);
        // В поле — эффективный размер: свой `textSize`, иначе унаследованный от пульта
        // (каскад resolveFont). «авто» показывается только когда явного размера нет нигде
        // (владелец 08.12.2026: одно поле вместо «авто + отдельное значение»).
        int shown = size;
        if (shown <= 0) {
            const auto font =
                remoteSchema::resolveFont(found ? cellJson : QJsonObject(), source ? source->screen : QJsonObject(), remote_);
            if (font.size) shown = *font.size;
        }
        QSignalBlocker blockSize(controls.size);
        controls.size->setValue(shown);
        controls.x->setValue(rect.x());
        controls.y->setValue(rect.y());
        controls.w->setValue(rect.width());
        controls.h->setValue(rect.height());
        // Флажок отмечен — поля надписи активны и видны; снят — карточка остаётся одной строкой.
        controls.row->setEnabled(found);
        controls.row->setVisible(found);
    }
    // Есть отмеченная надпись — раскрываем группу, чтобы её поля были на виду.
    if (auto* g = qobject_cast<AccordionGroup*>(findChild<QGroupBox*>(QStringLiteral("zoneServiceGroup"))))
        for (const ServiceControls& c : serviceControls_)
            if (c.check->isChecked()) {
                g->setExpanded(true);
                break;
            }
}

void ZoneEditorDialog::updateRoleChoices() {
    QSet<QString> existing;
    for (const Layer& l : layers_)
        if (!l.draft && !l.body()) existing.insert(l.role);
    const QString selected = roleBox_->currentData().toString();
    QSignalBlocker block(roleBox_);
    roleBox_->clear();
    for (const auto& r : screenRoles()) {
        if (existing.contains(roleText(r.role))) {
            continue;
        }
        roleBox_->addItem(RemoteView::screenModeName(roleText(r.role)), roleText(r.role));
    }
    const int keep = roleBox_->findData(selected);
    if (keep >= 0) roleBox_->setCurrentIndex(keep);
}

void ZoneEditorDialog::beginNewScreen() {
    if (layers_.isEmpty()) return;
    for (int i = 1; i < layers_.size(); ++i)
        if (layers_[i].draft) {
            showLayer(i);
            return;
        }
    updateRoleChoices();
    if (roleBox_->count() == 0) return; // у пульта уже есть все экраны
    // Размер экрана — по пропорциям области экрана корпуса.
    QSizeF size(320, 240);
    const auto display = layers_.first().current.screen;
    if (display && display->isValid()) size = QSizeF(320, std::round(320.0 * display->height() / display->width()));

    Layer l;
    l.key = QStringLiteral("draft:%1").arg(++draftSerial_); // уникален: старые записи истории не заденут новый черновик
    l.layout = l.key;
    l.modes = {l.key};
    l.draft = true;
    l.caption = tr("New screen");
    l.role = roleBox_->currentData().toString();
    // Оформление берётся у экрана этого пульта той же роли, иначе у первого: у всех экранов один вид.
    // Описание пульта уже прочитано при загрузке модели: файл заново не разбирается.
    QJsonObject donor;
    for (const auto& value : remote_.value(QStringLiteral("screens")).toArray()) {
        const QJsonObject screen = value.toObject();
        if (donor.isEmpty() || screen.value(QStringLiteral("role")).toString() == l.role) donor = screen;
        if (screen.value(QStringLiteral("role")).toString() == l.role) break;
    }
    // Картинки слоями (compose, layers) привязаны к id экрана и черновику не подходят.
    for (const char* field : {"background", "cell", "panel", "centerLastRow"})
        if (donor.contains(QLatin1String(field))) l.screen.insert(QLatin1String(field), donor.value(QLatin1String(field)));
    // Цвет и рамка плиток общие для пульта (блок "tiles"): у экрана их не остаётся.
    QJsonObject cell = l.screen.value(QStringLiteral("cell")).toObject();
    cell.remove(QStringLiteral("color"));
    cell.remove(QStringLiteral("border"));
    if (cell.isEmpty()) l.screen.remove(QStringLiteral("cell"));
    else l.screen.insert(QStringLiteral("cell"), cell);
    l.current.gap = donor.value(QStringLiteral("grid")).toObject().value(QStringLiteral("gap")).toDouble(zoneEditing::kDefaultGap);
    // Служебные зоны (шапка, часы, нижние кнопки) и размер — как у образца: экран выглядит как на пульте.
    const auto donorRef = donor.value(QStringLiteral("ref")).toArray();
    if (donorRef.size() == 2 && donorRef[0].toDouble() > 0 && donorRef[1].toDouble() > 0)
        size = QSizeF(donorRef[0].toDouble(), donorRef[1].toDouble());
    for (const auto& value : donor.value(QStringLiteral("cells")).toArray())
        if (!isSlot(value.toObject())) l.current.zones.append(value);
    // Плитки 2×2 (на узком экране длинного пульта три колонки не помещаются) — в области между служебными зонами.
    QRectF area(QPointF(0, 0), size);
    qreal top = 0;
    qreal bottom = size.height();
    for (const auto& value : l.current.zones) {
        const QRectF r = zoneEditing::rectOf(value.toObject());
        if (r.center().y() < size.height() / 3) top = std::max(top, r.bottom());
        else if (r.center().y() > size.height() * 0.7) bottom = std::min(bottom, r.top());
    }
    if (bottom - top > 40) area = QRectF(0, top, size.width(), bottom - top);
    // Новый экран берёт общую зону плиток пульта; без неё зона — своя, между служебными зонами.
    if (const auto shared = commonArea(false)) area = *shared;
    else l.current.ownArea = true;
    for (int i = 0; i < 4; ++i) {
        QJsonObject tile;
        tile.insert(QStringLiteral("id"), QStringLiteral("Slot%1").arg(i + 1));
        tile.insert(QStringLiteral("kind"), QStringLiteral("ScreenSlot"));
        zoneEditing::setRect(tile, gridCell(i, 2, 2, area, l.current.gap));
        tile.insert(QStringLiteral("radius"), 6);
        l.current.zones.append(tile);
    }
    l.current.screen = area;
    l.original.gap = l.current.gap;
    l.original.screen = l.current.screen;
    l.original.ownArea = l.current.ownArea;
    l.ref = size;
    layers_.append(l);
    {
        QSignalBlocker block(layerBox_);
        layerBox_->addItem(l.caption);
    }
    showLayer(static_cast<int>(layers_.size()) - 1);
}

void ZoneEditorDialog::cancelNewScreen() {
    if (!hasLayer() || !layer().draft) return;
    const int index = current_;
    layers_.removeAt(index);
    {
        QSignalBlocker block(layerBox_);
        layerBox_->removeItem(index);
    }
    current_ = -1;
    showLayer(index - 1);
}

void ZoneEditorDialog::createNewScreen() {
    if (!hasLayer() || !layer().draft) return;
    const Layer draft = layer(); // confirmDiscard() может перечитать модель

    QString base = draft.role;
    for (const auto& r : screenRoles()) {
        if (draft.role == roleText(r.role)) {
            base = roleText(r.role);
        }
    }
    QSet<QString> taken;
    for (const auto& value : remote_.value(QStringLiteral("screens")).toArray())
        taken.insert(value.toObject().value(QStringLiteral("id")).toString());
    const QString id = uniqueId(base, taken);

    QJsonObject screen = draft.screen; // оформление, правленное в черновике
    screen.insert(QStringLiteral("id"), id);
    screen.insert(QStringLiteral("role"), draft.role);
    screen.insert(QStringLiteral("ref"), QJsonArray{draft.ref.width(), draft.ref.height()});
    // Сколько плиток рисовать: колонки и ряды; координаты зон лежат в cells.
    const QSize grid = slotGrid(draft.current.zones);
    QJsonObject gridObject{{QStringLiteral("cols"), grid.width()}, {QStringLiteral("rows"), grid.height()}};
    if (draft.current.gap != zoneEditing::kDefaultGap) gridObject.insert(QStringLiteral("gap"), draft.current.gap);
    // Общая зона, которой нет в файле (её считали по плиткам), пишется экрану явно.
    const bool commonInFile = zoneEditing::rectOf(QJsonObject{
        {QStringLiteral("rect"), valueAt(remote_, {QStringLiteral("tiles"), QStringLiteral("area")})}}).isValid();
    if (draft.current.screen && (draft.current.ownArea || !commonInFile))
        gridObject.insert(QStringLiteral("area"), rectArray(*draft.current.screen));
    screen.insert(QStringLiteral("grid"), gridObject);
    screen.insert(QStringLiteral("cells"), draft.current.zones); // зоны ровно такие, как на холсте
    if (modifyRemote([screen](const QByteArray& text) { return zoneEditing::appendScreen(text, screen); }, id, false))
        note(tr("Screen created"));
}

void ZoneEditorDialog::removeScreen() {
    if (!hasLayer() || layer().body() || layer().draft) return;
    const QString id = layer().layout;
    if (QMessageBox::question(this, windowTitle(),
                              tr("Remove screen «%1»? Its zones will be deleted.").arg(RemoteView::screenModeName(id))) !=
        QMessageBox::Yes)
        return;
    if (modifyRemote([id](const QByteArray& text) { return zoneEditing::removeScreen(text, id); }, QString()))
        note(tr("Screen removed"));
}

// ── Регионы экрана (UI6) ──────────────────────────────────────────────────────

void ZoneEditorDialog::setScreenBandField(const QString& band, const QStringList& suffix, const QJsonValue& value,
                                          const QString& text) {
    if (writing_ || !hasLayer() || layer().body()) return;
    const QStringList base{QStringLiteral("regions"), band};
    const QStringList legacy{QStringLiteral("background"), band};
    if (layer().draft) {
        // Черновик живёт только в редакторе: поле меняет его вид, файл не трогаем.
        setScreenField(base + suffix, value);
        return;
    }
    const QJsonValue own = valueAt(layer().screen, base);       // screen.regions.<band>
    const QJsonValue old = valueAt(layer().screen, legacy);     // полоса v1, если ещё не перенесена
    QList<RegionChange> before, after;
    const bool removeWhole =
        suffix.isEmpty() ||
        (suffix.size() == 1 && suffix.first() == QLatin1String("height") && value.isDouble() &&
         value.toDouble() <= 0);
    if (removeWhole) {
        // Высоты нет или регион удаляется целиком: убираются оба ключа экрана, опустевшие
        // `regions`/`background` подчистит patchValue; иначе v1-ключ продолжил бы перекрывать
        // значение с пульта (UI6 п. 2).
        if (own.isUndefined() && old.isUndefined()) return;
        before = {RegionChange{base, own}, RegionChange{legacy, old}};
        after = {RegionChange{base, QJsonValue(QJsonValue::Undefined)},
                 RegionChange{legacy, QJsonValue(QJsonValue::Undefined)}};
    } else if (old.isObject()) {
        // Первая запись при существующей v1-полосе: весь объект полосы переносится в `regions`
        // как есть (без подмены `pinned`), правка ложится в перенесённый регион, v1-ключ уходит.
        QJsonObject moved = old.toObject();
        setValueAt(moved, suffix, value);
        before = {RegionChange{base, own}, RegionChange{legacy, old}};
        after = {RegionChange{base, moved}, RegionChange{legacy, QJsonValue(QJsonValue::Undefined)}};
    } else {
        const QStringList keys = base + suffix;
        const QJsonValue current = valueAt(layer().screen, keys);
        if (current == value) return;
        before = {RegionChange{keys, current}};
        after = {RegionChange{keys, value}};
    }
    undo_.push(new RegionCommand(this, layer().layout, before, after, text));
}

void ZoneEditorDialog::toggleOwnBand(bool header, bool on) {
    if (writing_ || !hasLayer() || layer().body()) return;
    const QString band = header ? QStringLiteral("header") : QStringLiteral("footer");
    QSet<QString>& intent = bandIntent_[layer().key];
    if (!on) {
        // Снятие флажка удаляет оба ключа экрана одной отменяемой записью (UI6 п. 2);
        // поля после этого показывают значение с пульта — их обновит перечитывание модели.
        intent.remove(band);
        setScreenBandField(band, {}, QJsonValue(QJsonValue::Undefined),
                           header ? tr("Own header off") : tr("Own footer off"));
        // Если ключей экрана не было, записи не случилось: поля выключит этот вызов,
        // иначе их обновило бы перечитывание модели внутри setScreenBandField.
        refreshBandFields();
        return;
    }
    // Постановка флажка ключа не создаёт (решение владельца 08.12): поля просто включаются,
    // а намерение переживёт перечитывание модели после записи соседнего поля.
    intent.insert(band);
    refreshBandFields();
}

void ZoneEditorDialog::refreshBandFields() {
    const bool onScreen = hasLayer() && !layer().body();
    // Решение владельца 08.12.2026: поля своей шапки/подвала включаются и видны только при
    // поставленном флажке — закрытая группа остаётся короткой, окно редактора можно уменьшить.
    const auto apply = [](const QList<QWidget*>& fields, const QList<QWidget*>& rows, bool on) {
        for (QWidget* widget : fields) {
            widget->setEnabled(on);
            widget->setVisible(on);
        }
        for (QWidget* widget : rows) widget->setVisible(on);
    };
    apply(ownHeaderFields_, ownHeaderRows_, onScreen && ownHeaderCheck_->isChecked());
    apply(ownFooterFields_, ownFooterRows_, onScreen && ownFooterCheck_->isChecked());
}

} // namespace harmony::app
