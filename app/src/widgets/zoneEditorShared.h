#pragma once

/**
 * @file zoneEditorShared.h
 * @brief Помощники редактора зон, общие для нескольких файлов ZoneEditorDialog
 *        (раньше — анонимное пространство имён zoneEditorDialog.cpp).
 */

#include "../zoneEditing.h"

#include "zoneEditorDialog.h"

#include "harmony/core/screenRoles.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QSignalBlocker>
#include <QStyle>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QMouseEvent>
#include <QList>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QStringList>
#include <QUndoCommand>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string_view>
#include <utility>

namespace harmony::app::zoneEditorDetail {

using ScreenRole = harmony::ScreenRole;

inline const std::array<ScreenRole, 6>& screenRoles() {
    return kScreenRoleTable;
}

inline QString roleText(std::string_view value) {
    return QString::fromUtf8(QByteArray::fromStdString(std::string(value)));
}

/**
 * @brief Команда истории для точечных правок profile.json (UI6 п. 5).
 *
 * `StateCommand` хранит только зоны слоя, а правки полей («Пульт»/«Экраны»: `display.regions`,
 * `screen.regions`, `tiles`, `cell`, `fonts` — включая перенос v1-полосы и снятие флажка «свой»)
 * отменяется этой командой: она применяет набор точечных правок к черновику модели — redo
 * даёт `after`, undo возвращает `before`. Запись отложенная: файл пишется при «Сохранить
 * изменения» (`applyRegionChanges` → `pending_`), а не сразу.
 */
class RegionCommand final : public QUndoCommand {
public:
    RegionCommand(ZoneEditorDialog* dialog, QString screenId, QList<ZoneEditorDialog::RegionChange> before,
                  QList<ZoneEditorDialog::RegionChange> after, const QString& text)
        : dialog_(dialog), screenId_(std::move(screenId)), before_(std::move(before)), after_(std::move(after)) {
        setText(text);
    }

    void undo() override { dialog_->applyRegionChanges(screenId_, before_); }
    void redo() override { dialog_->applyRegionChanges(screenId_, after_); }

private:
    ZoneEditorDialog* dialog_;
    QString screenId_;
    QList<ZoneEditorDialog::RegionChange> before_;
    QList<ZoneEditorDialog::RegionChange> after_;
};

/// Служебный элемент экрана: ячейка `ScreenLabel` с одним из этих id; первый id — для новой ячейки.
struct ServiceItem {
    const char* title;            ///< подпись флажка (переводится в ZoneEditorDialog)
    QStringList ids;              ///< id ячеек, которые считаются этим элементом
    QRectF place;                 ///< место новой ячейки в долях `ref`
};

inline const QList<ServiceItem>& serviceItems() {
    static const QList<ServiceItem> items{
        {QT_TRANSLATE_NOOP("ZoneEditorDialog", "Title"), {"Title", "Caption"}, {0.02, 0.01, 0.55, 0.08}},
        {QT_TRANSLATE_NOOP("ZoneEditorDialog", "Page number"), {"Page", "PageLabel"}, {0.02, 0.91, 0.25, 0.07}},
        {QT_TRANSLATE_NOOP("ZoneEditorDialog", "Clock"), {"Clock"}, {0.78, 0.01, 0.20, 0.07}},
        {QT_TRANSLATE_NOOP("ZoneEditorDialog", "Battery"), {"Battery"}, {0.64, 0.015, 0.12, 0.05}},
    };
    return items;
}

/**
 * @brief Сворачиваемая группа («аккордеон», решение владельца 08.12.2026).
 *
 * Карточка QGroupBox со своей строкой заголовка: стрелка (▼ открыта, ▶ закрыта) и подпись,
 * справа — слот для дополнительных контролов (`setHeaderWidget`): галочки «своя шапка/подвал»
 * и флажки служебных надписей доступны без раскрытия группы (решение владельца 08.12.2026:
 * раскрывать список ради галочки нельзя). Щелчок по заголовку сворачивает и разворачивает;
 * щелчок по контролам заголовка группе не достаётся.
 *
 * Свёрнутая группа показывает только заголовок: рамка карточки снимается свойством
 * `collapsed` (правила в modern.qss), поэтому под подписью не висит пустая рамка.
 */
class AccordionGroup : public QGroupBox {
    Q_OBJECT
public:
    explicit AccordionGroup(const QString& title, QWidget* parent = nullptr)
        : QGroupBox(parent), baseTitle_(title) {
        setProperty("accordion", true);
        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(10, 4, 10, 8);
        outer->setSpacing(0);
        header_ = new QWidget(this);
        // Фон строки заголовка чуть темнее страницы (владелец 08.12.2026: «у заголовков
        // фон темнее»). WA_StyledBackground — без него QWidget игнорирует background из QSS.
        header_->setObjectName(QStringLiteral("accordionHeader"));
        header_->setAttribute(Qt::WA_StyledBackground, true);
        headerRow_ = new QHBoxLayout(header_);
        headerRow_->setContentsMargins(0, 0, 0, 0);
        headerRow_->setSpacing(6);
        // Чекбокса раскрытия нет (решение владельца 08.12.2026): чекбоксы в заголовке —
        // только для настроек («своя шапка», служебные надписи); раскрытие — щелчком
        // по строке заголовка.
        toggle_ = new QLabel(header_);
        // Политика Preferred (не Ignored): Ignored сжимает подпись до нулевой ширины и
        // заголовок группы становится невидимым (проверено снапшотом 08.12.2026).
        toggle_->setCursor(Qt::PointingHandCursor);
        toggle_->setText(baseTitle_);
        // Заголовок раздела чуть темнее и жирнее остального текста (владелец 08.12.2026).
        QFont titleFont = toggle_->font();
        titleFont.setBold(true);
        toggle_->setFont(titleFont);
        // Группа не растягивается по высоте вкладки: свёрнутая — только строка заголовка,
        // раскрытая — высота полей (иначе чекбоксы заголовка плывут по пустой панели).
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        headerRow_->addWidget(toggle_);
        headerRow_->addStretch(1);
        headerSlot_ = new QWidget(header_);
        auto* slotRow = new QHBoxLayout(headerSlot_);
        slotRow->setContentsMargins(0, 0, 0, 0);
        slotRow->setSpacing(8);
        headerRow_->addWidget(headerSlot_);
        outer->addWidget(header_);
        content_ = new QWidget(this);
        form_ = new QFormLayout(content_);
        form_->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
        form_->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
        form_->setHorizontalSpacing(8);
        form_->setVerticalSpacing(6);
        form_->setContentsMargins(0, 4, 0, 0);
        outer->addWidget(content_);
        setExpanded(false);
    }

    /// Форма внутри группы: поля добавляются в неё, как в обычный QGroupBox.
    [[nodiscard]] QFormLayout* form() const { return form_; }

    /// Дополнительные контролы заголовка (галочки): видны и работают без раскрытия группы.
    void setHeaderWidget(QWidget* widget) {
        static_cast<QHBoxLayout*>(headerSlot_->layout())->addWidget(widget);
    }

    /// Убрать подпись группы из заголовка (решение владельца 08.12.2026: для «Шапки»/«Подвала»
    /// одна надпись — текст чекбокса «Своя шапка/подвал на этом экране», без дубля).
    /// Чекбоксы при этом встают слева, где раньше была подпись (вопрос владельца 08.12.2026).
    void setShowTitle(bool on) {
        toggle_->setVisible(on);
        if (!on) {
            const int idx = headerRow_->indexOf(headerSlot_);
            if (idx != 0) {
                headerRow_->removeWidget(headerSlot_);
                headerRow_->insertWidget(0, headerSlot_);
            }
        }
    }

    /// Щелчок по строке заголовка сворачивает/разворачивает группу; для групп, которые
    /// открывает только свой чекбокс, выключается (иначе щелчок открыл бы пустую карточку).
    void setClickExpands(bool on) {
        clickExpands_ = on;
    }

    /// Группа без строки заголовка: раскрыта всегда, сворачивания нет (решение владельца
    /// 08.12.2026: «убрать заголовки — и сразу раскрыть список, спокойно его показывать»).
    /// Рамка карточки остаётся: поля по-прежнему отделены от соседних блоков.
    void setAlwaysOpen() {
        setClickExpands(false);
        header_->setVisible(false);
        setProperty("card", true);
        setExpanded(true);
    }

    /**
     * @brief Карточка вместо аккордеона: белая рамка, заголовок-название и метка области действия.
     *
     * Не сворачивается щелчком (раскрытием управляют чекбоксы заголовка и код), заголовок без
     * тёмной полосы. Метка — «этот экран» / «все экраны»: сразу видно, на что действует правка.
     * @param scope Текст метки; пусто — метки нет.
     * @param allScreens Метка «для всех»: другой цвет, чем у метки «этого экрана».
     */
    void setCard(const QString& scope = QString(), bool allScreens = false) {
        setClickExpands(false);
        toggle_->setCursor(Qt::ArrowCursor);
        setProperty("card", true);
        setScope(scope, allScreens);
        setExpanded(true);
    }

    /// Поменять метку области действия карточки; пустой текст прячет её.
    void setScope(const QString& text, bool allScreens = false) {
        if (scope_ == nullptr) {
            scope_ = new QLabel(header_);
            scope_->setObjectName(QStringLiteral("scopeChip"));
            scope_->setAttribute(Qt::WA_StyledBackground, true);
            headerRow_->insertWidget(1, scope_); // сразу после названия, до распорки
        }
        scope_->setText(text);
        scope_->setVisible(!text.isEmpty());
        scope_->setProperty("all", allScreens);
        scope_->style()->unpolish(scope_);
        scope_->style()->polish(scope_);
    }

    void setExpanded(bool on) {
        expanded_ = on;
        content_->setVisible(on);
        // Стиль карточки снимается в свёрнутом виде: свойство требует повторной отрисовки.
        setProperty("collapsed", !on);
        style()->unpolish(this);
        style()->polish(this);
    }

    [[nodiscard]] bool isExpanded() const { return expanded_; }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        // Сворачивает только строка заголовка; клики по её контролам до группы не доходят
        // (контролы — дети и сами получают mouse-события).
        if (clickExpands_ && event->button() == Qt::LeftButton &&
            event->position().y() <= header_->y() + header_->height()) {
            setExpanded(!expanded_);
            event->accept();
            return;
        }
        QGroupBox::mousePressEvent(event);
    }

private:
    QString baseTitle_;
    bool clickExpands_ = true;
    QHBoxLayout* headerRow_ = nullptr;
    QWidget* header_ = nullptr;
    QLabel* toggle_ = nullptr;
    QLabel* scope_ = nullptr; ///< метка области действия («этот экран»), создаётся в setScope()
    QWidget* headerSlot_ = nullptr;
    QWidget* content_ = nullptr;
    QFormLayout* form_ = nullptr;
    bool expanded_ = false;
};

/// Значение по пути ключей; Undefined — ключа нет.
inline QJsonValue valueAt(const QJsonObject& object, const QStringList& keys) {
    QJsonValue value = object;
    for (const QString& key : keys) value = value.toObject().value(key);
    return value;
}

/// Записать значение по пути ключей; Undefined — удалить ключ, опустевшие объекты на пути тоже.
inline void setValueAt(QJsonObject& object, const QStringList& keys, const QJsonValue& value) {
    if (keys.isEmpty()) return;
    if (keys.size() == 1) {
        if (value.isUndefined()) object.remove(keys.first());
        else object.insert(keys.first(), value);
        return;
    }
    QJsonObject child = object.value(keys.first()).toObject();
    setValueAt(child, keys.mid(1), value);
    if (child.isEmpty()) object.remove(keys.first());
    else object.insert(keys.first(), child);
}

/// Значение из списка констант ядра как QString.
inline QString fromView(std::string_view value) { return QString::fromLatin1(value.data(), static_cast<qsizetype>(value.size())); }

/// Зона — плитка экрана (а не заголовок, боковая кнопка или панель).
inline bool isSlot(const QJsonObject& zone) {
    return zone.value(QStringLiteral("kind")).toString(QStringLiteral("ScreenSlot")) == QLatin1String("ScreenSlot");
}

/**
 * @brief Зона плиток по самим плиткам: прямоугольник, который они занимают, плюс зазор вокруг.
 * @return nullopt — у экрана нет плиток.
 */
inline std::optional<QRectF> tilesBounds(const QJsonArray& zones, qreal gap) {
    QRectF area;
    for (const auto& value : zones) {
        const QJsonObject zone = value.toObject();
        if (isSlot(zone)) area = area.isNull() ? zoneEditing::rectOf(zone) : area.united(zoneEditing::rectOf(zone));
    }
    if (!area.isValid()) return std::nullopt;
    return area.adjusted(-gap, -gap, gap, gap);
}

/// `[x, y, w, h]` с округлением до сотых, как пишутся прямоугольники в profile.json.
inline QJsonArray rectArray(const QRectF& r) {
    using zoneEditing::round2;
    return {round2(r.x()), round2(r.y()), round2(r.width()), round2(r.height())};
}

/**
 * @brief Сетка плиток экрана: колонки и ряды по числу различных x и y левых верхних углов плиток.
 * @return Размер cols × rows, каждое значение от 1 до 12.
 */
inline QSize slotGrid(const QJsonArray& zones) {
    QSet<int> xs;
    QSet<int> ys;
    for (const auto& value : zones) {
        const QJsonObject zone = value.toObject();
        if (!isSlot(zone)) continue;
        const QRectF r = zoneEditing::rectOf(zone);
        xs.insert(static_cast<int>(std::lround(r.x())));
        ys.insert(static_cast<int>(std::lround(r.y())));
    }
    return {std::clamp(static_cast<int>(xs.size()), 1, 12), std::clamp(static_cast<int>(ys.size()), 1, 12)};
}

} // namespace harmony::app::zoneEditorDetail
