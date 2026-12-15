/**
 * @file zoneEditorDialog.cpp
 * @brief Редактор зон пультов в profile.json: зоны корпуса и ячейки экранов.
 */

#include "zoneEditorDialog.h"
#include "zoneEditorShared.h"

#include "../icons.h"
#include "../labels.h"
#include "../modelKeysQt.h"
#include "../modern/remoteView.h"
#include "../remoteResources.h"
#include "../remoteSchema.h"
#include "../theme.h"
#include "../zoneEditing.h"

#include "harmony/core/remoteProfile.h"

#include <QAction>
#include <QCompleter>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QSpinBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFrame>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPalette>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QProcess>
#include <QScrollArea>
#include <QSplitter>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QUndoCommand>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace harmony::app {

using namespace zoneEditorDetail;

namespace {

/// Команда истории: записать слою состояние.
class StateCommand final : public QUndoCommand {
public:
    StateCommand(ZoneEditorDialog* dialog, const QString& layerKey, const ZoneEditorDialog::State& before,
                 const ZoneEditorDialog::State& after, const QString& text, const QString& mergeKey = {})
        : dialog_(dialog), layerKey_(layerKey), before_(before), after_(after), mergeKey_(mergeKey) {
        setText(text);
    }

    void undo() override { dialog_->applyState(layerKey_, before_); }
    void redo() override { dialog_->applyState(layerKey_, after_); }

    int id() const override { return mergeKey_.isEmpty() ? 0 : 1; }
    bool mergeWith(const QUndoCommand* other) override {
        const auto* cmd = static_cast<const StateCommand*>(other);
        if (cmd->layerKey_ != layerKey_ || cmd->mergeKey_.isEmpty() || cmd->mergeKey_ != mergeKey_) return false;
        after_ = cmd->after_;
        return true;
    }

private:
    ZoneEditorDialog* dialog_;
    QString layerKey_;
    ZoneEditorDialog::State before_;
    ZoneEditorDialog::State after_;
    QString mergeKey_;
};

/// Все модели для выбора в редакторе: проверенные и новые папки внешних ресурсов.
QStringList editableModels() {
    return remoteResources::modelIds();
}

QString modelName(const QString& id) {
    for (const auto& profile : harmony::remoteProfiles) {
        if (profile.id == id.toStdString()) return QString::fromStdString(profile.name);
    }
    // Новая модель могла быть отклонена загрузчиком: имя читаем из её profile.json.
    const QJsonObject profile = remoteResources::readRemote(id).remote;
    // При несовпадении id и папки показываем id: так ошибка сразу видна.
    if (profile.value(QStringLiteral("id")).toString() == id) {
        const QString name = profile.value(QStringLiteral("name")).toString().trimmed();
        if (!name.isEmpty()) return name;
    }
    return id;
}

/// Заголовок экрана выбранной роли (как в списке экранов).
QString roleTitle(const QString& role) {
    for (const auto& r : screenRoles()) {
        if (role == QString::fromUtf8(QByteArray::fromStdString(std::string(r.role)))) {
            return RemoteView::screenModeName(role);
        }
    }
    return role;
}

/// Цвет фона экрана и плиток, если в profile.json он не задан.
constexpr const char* kDefaultBackground = "#0b3442";

/// Название способа подключения (`connection.driver`).
QString driverTitle(const QString& id) {
    if (id == QLatin1String("usb-net")) return QCoreApplication::translate("ZoneEditorDialog", "USB network");
    if (id == QLatin1String("usb-hid")) return QCoreApplication::translate("ZoneEditorDialog", "USB HID");
    if (id == QLatin1String("hub")) return QCoreApplication::translate("ZoneEditorDialog", "Harmony Hub over the network");
    if (id == QLatin1String("mh")) return QCoreApplication::translate("ZoneEditorDialog", "MyHarmony over the network");
    if (id == QLatin1String("none")) return QCoreApplication::translate("ZoneEditorDialog", "No connection");
    return id;
}

} // namespace

// ── Подпись с сокращением ─────────────────────────────────────────────────────

ElidedLabel::ElidedLabel(QWidget* parent) : QLabel(parent) {
    // Ignored по ширине: подпись не растягивает окно под длинный текст.
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
}

void ElidedLabel::setFullText(const QString& text) {
    if (full_ == text) return;
    full_ = text;
    setToolTip(text);
    elide();
}

void ElidedLabel::resizeEvent(QResizeEvent* event) {
    QLabel::resizeEvent(event);
    elide();
}

void ElidedLabel::elide() {
    constexpr int kMinimumWidth = 32; // при совсем узкой подписи показываем хотя бы многоточие
    QLabel::setText(fontMetrics().elidedText(full_, Qt::ElideRight, std::max(kMinimumWidth, width())));
}

ZoneEditorDialog::ZoneEditorDialog(const QString& model, QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Zone Editor"));
    resize(1280, 800);

    // ── Панель инструментов ──
    auto* toolbar = new QToolBar(this);
    toolbar->setIconSize({18, 18});
    toolbar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toolbar->setMovable(false);
    toolbar->setFloatable(false);

    auto* undoAction = undo_.createUndoAction(this, tr("Undo"));
    undoAction->setShortcut(QKeySequence::Undo);
    undoAction->setIcon(icons::make(icons::Icon::Undo));
    toolbar->addAction(undoAction);

    auto* redoAction = undo_.createRedoAction(this, tr("Redo"));
    redoAction->setShortcut(QKeySequence::Redo);
    redoAction->setIcon(icons::make(icons::Icon::Redo));
    toolbar->addAction(redoAction);

    toolbar->addSeparator();

    drawAction_ = toolbar->addAction(tr("Draw Zone"));
    drawAction_->setCheckable(true);
    drawAction_->setShortcut(Qt::Key_D);
    drawAction_->setIcon(icons::make(icons::Icon::Plus));
    connect(drawAction_, &QAction::toggled, this, [this](bool on) {
        if (canvas_) canvas_->setDrawMode(on);
    });

    duplicateAction_ = toolbar->addAction(tr("Duplicate"));
    duplicateAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    duplicateAction_->setEnabled(false);
    connect(duplicateAction_, &QAction::triggered, this, &ZoneEditorDialog::duplicateZones);

    deleteAction_ = toolbar->addAction(tr("Delete"));
    deleteAction_->setObjectName(QStringLiteral("deleteZones"));
    deleteAction_->setShortcut(QKeySequence::Delete);
    deleteAction_->setEnabled(false);
    connect(deleteAction_, &QAction::triggered, this, &ZoneEditorDialog::removeZones);

    toolbar->addSeparator();

    copyAction_ = toolbar->addAction(tr("Copy"));
    copyAction_->setShortcut(QKeySequence::Copy);
    copyAction_->setEnabled(false);
    connect(copyAction_, &QAction::triggered, this, &ZoneEditorDialog::copyZones);

    auto* pasteAction = toolbar->addAction(tr("Paste"));
    pasteAction->setShortcut(QKeySequence::Paste);
    connect(pasteAction, &QAction::triggered, this, &ZoneEditorDialog::pasteZones);

    selectAllAction_ = toolbar->addAction(tr("Select all"));
    selectAllAction_->setObjectName(QStringLiteral("selectAll"));
    selectAllAction_->setShortcut(QKeySequence::SelectAll);
    selectAllAction_->setEnabled(false);
    connect(selectAllAction_, &QAction::triggered, this, &ZoneEditorDialog::selectAll);

    autoAction_ = toolbar->addAction(tr("Auto zones"));
    autoAction_->setObjectName(QStringLiteral("autoZones"));
    autoAction_->setToolTip(tr("Recognize buttons on the photo (tools/autoZones.py, Python + opencv). "
                               "Boxes overlapping the zones already on the screen are skipped: delete them first "
                               "(%1, then %2) if you want to replace them. "
                               "Rename the added zones and fix or delete what is not needed. "
                               "Press the button again to stop recognition.")
                                .arg(labels::shortcut(QKeySequence::SelectAll), labels::shortcut(QKeySequence::Delete)));
    autoAction_->setEnabled(false);
    connect(autoAction_, &QAction::triggered, this, &ZoneEditorDialog::runAutoZones);

    toolbar->addSeparator();

    // Выравнивание выделенных зон: меню, чтобы восемь команд не занимали всю панель.
    auto* alignMenu = new QMenu(this);
    auto* alignButton = new QToolButton(this);
    alignButton->setText(tr("Align selected"));
    alignButton->setToolTip(tr("Select several zones with %1. The first selected zone is the reference.")
                                .arg(labels::modifier(Qt::ControlModifier)));
    alignButton->setMenu(alignMenu);
    alignButton->setPopupMode(QToolButton::InstantPopup);
    toolbar->addWidget(alignButton);
    const QStringList alignLabels = {tr("Left"), tr("Right"), tr("Top"),   tr("Bottom"),
                                     tr("H.Center"), tr("V.Center"), tr("Width"), tr("Height")};
    for (int i = 0; i < 8; ++i) {
        auto* act = alignMenu->addAction(alignLabels[i]);
        act->setEnabled(false);
        connect(act, &QAction::triggered, this, [this, i]() { align(static_cast<Align>(i)); });
        alignActions_.append(act);
    }

    // ── Холст слева ──
    canvas_ = new ZoneCanvas(this);
    // Распорка прижимает «Вписать в окно» к правому краю панели.
    auto* toolbarSpacer = new QWidget(this);
    toolbarSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(toolbarSpacer);
    auto* fit = toolbar->addAction(tr("Fit to window"));
    connect(fit, &QAction::triggered, canvas_, &ZoneCanvas::fitView);
    for (auto* action : {drawAction_, duplicateAction_, deleteAction_, copyAction_, pasteAction, selectAllAction_}) {
        action->setShortcutContext(Qt::WidgetWithChildrenShortcut);
        canvas_->addAction(action); // ввод в полях не запускает команды над зонами
    }
    connect(canvas_, &ZoneCanvas::geometryEdited, this, &ZoneEditorDialog::onCanvasGeometry);
    connect(canvas_, &ZoneCanvas::zoneDrawn, this, &ZoneEditorDialog::addZone);
    // Линии шапки и подвала, перетянутые мышью, пишутся так же, как поля «Header»/«Footer»:
    // при поставленном флажке — регион экрана, иначе общий регион пульта (UI6/UI6c).
    connect(canvas_, &ZoneCanvas::backgroundBandChanged, this, [this](const QString& zone, qreal height) {
        const bool header = zone == QLatin1String("header");
        const bool own = hasLayer() && !layer().body() &&
                         (header ? ownHeaderCheck_->isChecked() : ownFooterCheck_->isChecked());
        const QString text = header ? tr("Change header") : tr("Change footer");
        const QJsonValue value = zoneEditing::round2(height);
        if (own) setScreenBandField(zone, {QStringLiteral("height")}, value, text);
        else setRemoteBandField(zone, {QStringLiteral("height")}, value, text);
    });
    connect(canvas_, &ZoneCanvas::drawModeChanged, drawAction_, &QAction::setChecked);
    connect(canvas_, &ZoneCanvas::selectionChanged, this, [this]() {
        syncListSelection();
        refreshProperties();
        refreshContext();
    });
    connect(canvas_, &ZoneCanvas::itemActivated, this, [this](int item) {
        if (item == ZoneCanvas::SCREEN_ITEM) {
            // Двойной клик на рамке экрана корпуса: переключиться на первый слой экрана.
            if (!hasLayer() || !layer().body()) return;
            if (layers_.size() > 1) showLayer(1);
        } else if (item >= 0) {
            // Двойной клик на зоне: перейти к её id в редакторе свойств.
            idEdit_->setFocus();
            idEdit_->selectAll();
        }
    });
    connect(canvas_, &ZoneCanvas::statusChanged, this, &ZoneEditorDialog::note);

    // ── Правая панель ──
    auto* rightPanel = new QWidget(this);
    rightPanel->setObjectName("zoneProperties");
    rightPanel->setAttribute(Qt::WA_StyledBackground);
    auto* rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->setContentsMargins(12, 12, 12, 12);
    rightLayout->setSpacing(10);

    // Выбор модели и слоя
    auto* headerLayout = new QFormLayout;
    headerLayout->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    headerLayout->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setHorizontalSpacing(8);
    headerLayout->setVerticalSpacing(6);

    modelBox_ = new QComboBox(this);
    modelBox_->setObjectName("zoneModel");
    const QStringList models = editableModels();
    for (const QString& id : models) {
        modelBox_->addItem(modelName(id), id);
    }
    connect(modelBox_, qOverload<int>(&QComboBox::currentIndexChanged), this,
            &ZoneEditorDialog::onModelChosen);
    headerLayout->addRow(tr("Remote:"), modelBox_);

    layerBox_ = new QComboBox(this);
    layerBox_->setObjectName("zoneLayer");
    connect(layerBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index >= 0 && index < layers_.size()) showLayer(index);
    });
    // Слой холста выбирают верхние вкладки («Корпус»/«Экраны», решение владельца
    // 08.12.2026); выпадающий список скрыт, но остаётся в дереве для тестов.
    auto* editingLabel = new QLabel(tr("Editing:"), this);
    headerLayout->addRow(editingLabel, layerBox_);
    editingLabel->hide();
    layerBox_->hide();
    rightLayout->addLayout(headerLayout);

    // Вкладки (решение владельца 08.12.2026): «Корпус» / «Экраны» / «Проверка» / «Параметры».
    // «Проверка» поднята на уровень верхних вкладок, поэтому подвкладки «Зоны» и «Настройка»
    // не нужны: содержимое «Корпуса» и «Экранов» показывается сразу. Верхние вкладки
    // задают слой холста («Корпус» — корпус, «Экраны» — открытый экран).
    auto* tabs = new QTabWidget(this);
    tabs->setObjectName("zoneTabs");
    tabs->setDocumentMode(true);
    rightLayout->addWidget(tabs, 1);

    // Страница вкладки в прокрутке: при раскрытых группах прокручивается вкладка, а не окно
    // (замечание владельца 08.12.2026: раскрытые все группы не помещались на экран).
    // `index` — позиция вкладки (для «Проверки», создаваемой после «Параметров»).
    const auto addTabPage = [tabs](QWidget* page, const QString& title, int index = -1) {
        auto* scroll = new QScrollArea;
        scroll->setObjectName(QStringLiteral("zoneScroll"));
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        // Фон страницы — светло-серый, как диалог изначално (#f1f3f6 в QSS; токен Window
        // #e8ecf1), а не белый: белое режет глаза (владелец 08.12.2026). Палитрой, а не
        // QSS: обычный QWidget игнорирует background из таблицы стилей без WA_StyledBackground.
        page->setAutoFillBackground(true);
        QPalette pagePalette = page->palette();
        pagePalette.setColor(QPalette::Window, harmony::app::theme::color(harmony::app::theme::Color::Window));
        page->setPalette(pagePalette);
        scroll->setWidget(page);
        if (index < 0) tabs->addTab(scroll, title);
        else tabs->insertTab(index, scroll, title);
        return scroll;
    };

    // Вкладка «Зоны»
    auto* zonesPage = new QWidget(this);
    auto* zonesLayout = new QVBoxLayout(zonesPage);
    zonesLayout->setContentsMargins(0, 12, 0, 0);
    zonesLayout->setSpacing(10);
    addTabPage(zonesPage, tr("Body"));

    selectionHint_ = new QLabel(tr("Select a button on the photo, or click Draw Zone and drag a rectangle."), this);
    selectionHint_->setWordWrap(true);
    selectionHint_->setObjectName("pageMeta");
    zonesLayout->addWidget(selectionHint_);

    // Только для корпуса: есть ли у пульта экран. Включение создаёт зону экрана на фото,
    // дальше она правится как любая зона; выключение удаляет её.
    screenCheck_ = new QCheckBox(tr("The remote has a screen"), this);
    screenCheck_->setObjectName("zoneScreenArea");
    screenCheck_->setToolTip(tr("When on, a screen zone is created on the photo: move and resize it like any other zone."));
    connect(screenCheck_, &QCheckBox::toggled, this, &ZoneEditorDialog::setScreenArea);
    zonesLayout->addWidget(screenCheck_);

    zoneList_ = new QListWidget(this);
    zoneList_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    zoneList_->setMinimumHeight(90);
    connect(zoneList_, &QListWidget::itemSelectionChanged, this, &ZoneEditorDialog::onListSelection);
    zonesLayout->addWidget(zoneList_, 1);

    // Заголовок «Свойства · имя» убран (решение владельца 08.12.2026): имя и тип видны
    // в списке зон, дубль под списком не нужен. Поля сразу раскрыты, без строк заголовков.

    // «Кнопка»: id, вид и действие. Группа всегда раскрыта, без строки заголовка.
    auto* buttonGroup = new AccordionGroup(tr("Button"), this);
    buttonGroup->setObjectName("zoneButtonGroup");
    buttonGroup->setAlwaysOpen();
    buttonForm_ = buttonGroup->form();

    idEdit_ = new QLineEdit(this);
    connect(idEdit_, &QLineEdit::editingFinished, this, &ZoneEditorDialog::applyId);
    buttonForm_->addRow(tr("Button ID:"), idEdit_);
    idEdit_->setToolTip(tr("The ID links this zone to a remote button, for example VolumeUp or Play. Renaming it does not move existing command assignments."));

    kindBox_ = new QComboBox(this);
    kindBox_->setObjectName("zoneKind");
    connect(kindBox_, qOverload<int>(&QComboBox::currentIndexChanged), this, &ZoneEditorDialog::applyKind);
    buttonForm_->addRow(tr("Kind:"), kindBox_);

    // «Положение и размер»: прямоугольник, радиус и форма подложки. Ниже полей кнопки
    // (решение владельца 08.12.2026), всегда раскрыта, без строки заголовка.
    auto* geometryGroup = new AccordionGroup(tr("Position and size"), this);
    geometryGroup->setObjectName("zoneGeometryGroup");
    geometryGroup->setAlwaysOpen();
    QFormLayout* const geometryLayout = geometryGroup->form();
    geometryForm_ = geometryLayout;

    // Две пары полей в сетке 2×2: подписи узкие, поля тянутся поровну.
    auto* rectLayout = new QGridLayout;
    rectLayout->setContentsMargins(0, 0, 0, 0);
    rectLayout->setHorizontalSpacing(6);
    rectLayout->setVerticalSpacing(4);
    const auto addRectBox = [&](const QString& caption, qreal minimum, int row, int column) {
        auto* box = new QDoubleSpinBox(this);
        box->setObjectName(QStringLiteral("zoneRect%1").arg(row * 2 + column)); // 0 — X, 1 — Y, 2 — W, 3 — H
        box->setDecimals(2);
        box->setRange(minimum, 99999);
        box->setSingleStep(1);
        box->setMinimumWidth(78);
        box->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        connect(box, &QDoubleSpinBox::editingFinished, this, &ZoneEditorDialog::applyRect);
        auto* label = new QLabel(caption, this);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        rectLayout->addWidget(label, row, column * 2);
        rectLayout->addWidget(box, row, column * 2 + 1);
        return box;
    };
    xBox_ = addRectBox(QStringLiteral("X:"), -99999, 0, 0);
    yBox_ = addRectBox(QStringLiteral("Y:"), -99999, 0, 1);
    wBox_ = addRectBox(tr("W:"), 0, 1, 0);
    hBox_ = addRectBox(tr("H:"), 0, 1, 1);
    // Радиус — третьей строкой той же сетки: поле начинается в той же колонке, что и поля
    // границ (владелец 08.12.2026 — отдельной строкой формы оно уезжало влево).
    radiusBox_ = new QDoubleSpinBox(this);
    radiusBox_->setDecimals(2);
    radiusBox_->setRange(-1, 999);
    radiusBox_->setSingleStep(0.5);
    radiusBox_->setMinimumWidth(78);
    radiusBox_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    radiusBox_->setToolTip(tr("0: square corners. Positive: radius in pixels. Negative: fraction of the shorter side (-0.5: circle)."));
    connect(radiusBox_, &QDoubleSpinBox::valueChanged, this, &ZoneEditorDialog::applyRadius);
    radiusLabel_ = new QLabel(tr("Radius:"), this);
    radiusLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    rectLayout->addWidget(radiusLabel_, 2, 0);
    rectLayout->addWidget(radiusBox_, 2, 1);
    rectLayout->setColumnStretch(1, 1);
    rectLayout->setColumnStretch(3, 1);

    geometryLayout->addRow(tr("Position and size:"), rectLayout);

    // Роль подложки ScreenPanel: форма, которой она рисуется на экране без картинок.
    panelRoleBox_ = new QComboBox(this);
    panelRoleBox_->setObjectName("zonePanelRole");
    panelRoleBox_->addItem(tr("Band (may go beyond the screen)"), "band");
    panelRoleBox_->addItem(tr("Side panel"), "side");
    panelRoleBox_->addItem(tr("Ring around buttons"), "oval");
    panelRoleBox_->setToolTip(tr("How the screen panel is drawn when the screen has no pictures; its colour is set on the Screens tab."));
    connect(panelRoleBox_, qOverload<int>(&QComboBox::activated), this, &ZoneEditorDialog::applyPanelRole);
    geometryLayout->addRow(tr("Panel shape:"), panelRoleBox_);

    // «Подпись» (UI7): текст самой ячейки — рендер читает его прямо из ячейки, каскада нет,
    // поэтому поле только на слое экрана («Корпус» показывает и физические кнопки).
    zoneLabel_.edit = new QLineEdit(this);
    zoneLabel_.edit->setObjectName("zoneLabel");
    zoneLabel_.edit->setToolTip(tr("The text drawn on this cell. Screens only: physical buttons carry no text."));
    connect(zoneLabel_.edit, &QLineEdit::editingFinished, this, [this] {
        applyZoneWord(QStringLiteral("label"), zoneLabel_.edit->text().trimmed());
    });
    auto* zoneLabelReset = new QToolButton(this);
    zoneLabelReset->setObjectName("zoneLabelReset");
    zoneLabelReset->setText(tr("Reset"));
    zoneLabelReset->setAutoRaise(true);
    zoneLabelReset->setToolTip(tr("Remove the text from this cell."));
    connect(zoneLabelReset, &QToolButton::clicked, this, [this] { applyZoneWord(QStringLiteral("label"), QString()); });
    zoneLabel_.row = new QWidget(this);
    zoneLabel_.row->setObjectName("zoneLabelRow");
    auto* zoneLabelLayout = new QHBoxLayout(zoneLabel_.row);
    zoneLabelLayout->setContentsMargins(0, 0, 0, 0);
    zoneLabelLayout->setSpacing(6);
    zoneLabelLayout->addWidget(zoneLabel_.edit, 1);
    zoneLabelLayout->addWidget(zoneLabelReset);
    // Строка «Подпись» добавляется к вкладке «Экраны» ниже (своя группа «Подпись ячейки»).

    // Боковые надписи могут иметь свой цвет текста. Для плиток доступны только общие поля.
    auto* tilesStyleGroup = new AccordionGroup(tr("Text colour:"), this);
    tilesStyleGroup->setObjectName("zoneColoursGroup");
    tilesStyleGroup->setCard(tr("Selected cell"));
    coloursGroup_ = tilesStyleGroup;
    QFormLayout* const tilesStyleForm = tilesStyleGroup->form();
    addTileStyleRows(tilesStyleForm, QStringLiteral("zone"), TileLevel::Zone, zoneTileFields_);

    // «Содержимое ячейки»: что показывать в ячейке экрана (`V6c`, `V6f`). Группа прячется,
    // когда не видно ни одного поля (UI3): на слое «Корпус» таких полей нет.
    auto* contentGroup = new AccordionGroup(tr("Cell content"), this);
    contentGroup->setObjectName("zoneContentGroup");
    contentGroup->setCard(tr("Selected cell"));
    contentGroup_ = contentGroup;
    contentForm_ = contentGroup->form();

    // Одинаковые поля на уровнях пульта и экрана. Ячейке оставляем только параметры надписи.
    enum class FieldKind { Choice, Fraction, Pixels };
    const auto addContentRows = [this](QFormLayout* form, const QString& prefix, TileLevel level) {
        const auto addContentField = [this, form, level, prefix](const QString& key, const QString& suffix, const QString& caption,
                                            FieldKind kind, const QList<std::pair<QString, QString>>& options,
                                            bool anyScreenCell = false) {
            if (level == TileLevel::Zone && !anyScreenCell && key != "textAlign") return;
            const QString name = prefix + suffix;
            ContentField field;
            field.level = level;
            field.key = key;
            field.anyScreenCell = anyScreenCell;
            field.row = new QWidget(this);
            auto* rowLayout = new QHBoxLayout(field.row);
            rowLayout->setContentsMargins(0, 0, 0, 0);
            rowLayout->setSpacing(6);
            // Все поля значения одной ширины: подписи источника стоят столбцом, строка не
            // растягивает окно свойств, а список показывает выбранное значение целиком.
            const auto fitEditor = [](QWidget* editor) { editor->setFixedWidth(120); };
            if (kind == FieldKind::Choice) {
                field.box = new QComboBox(this);
                field.box->setObjectName(name);
                for (const auto& [text, value] : options) field.box->addItem(text, value);
                connect(field.box, qOverload<int>(&QComboBox::activated), this,
                        [this, field] { applyContentField(field); });
                fitEditor(field.box);
                rowLayout->addWidget(field.box);
            } else if (kind == FieldKind::Fraction) {
                field.number = new QDoubleSpinBox(this);
                field.number->setObjectName(name);
                field.number->setDecimals(2);
                field.number->setRange(0.10, 1.00);
                field.number->setSingleStep(0.05);
                field.number->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                field.number->setKeyboardTracking(false);
                if (key == "radius") {
                    field.number->setRange(-1, 999);
                    field.number->setSingleStep(0.5);
                    field.number->setToolTip(radiusBox_->toolTip());
                } else {
                    field.number->setToolTip(tr("Fraction of the shorter side of the tile."));
                }
                connect(field.number, &QDoubleSpinBox::valueChanged, this,
                        [this, field] { applyContentField(field); });
                fitEditor(field.number);
                rowLayout->addWidget(field.number);
            } else {
                field.pixels = new QSpinBox(this);
                field.pixels->setObjectName(name);
                field.pixels->setRange(harmony::app::remoteSchema::kTextSizeMin,
                                       harmony::app::remoteSchema::kTextSizeMax);
                field.pixels->setKeyboardTracking(false);
                if (level != TileLevel::Zone) {
                    field.pixels->setMinimum(remoteSchema::kTextSizeMin - 1);
                    field.pixels->setSpecialValueText(tr("auto"));
                }
                field.pixels->setSingleStep(1);
                field.pixels->setSuffix(QStringLiteral(" px"));
                field.pixels->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                field.pixels->setToolTip(tr("Text size:"));
                connect(field.pixels, &QSpinBox::valueChanged, this,
                        [this, field] { applyContentField(field); });
                fitEditor(field.pixels);
                rowLayout->addWidget(field.pixels);
            }
            // Источник значения — пояснение приглушённой краской, а не второе поле: подпись
            // не забирает ширину у формы и не выглядит как поле ввода.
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
            field.reset->setToolTip(tr("Remove the key from this level: the value then comes from the level above or the default."));
            connect(field.reset, &QToolButton::clicked, this, [this, field] { applyContentField(field, true); });
            rowLayout->addWidget(field.reset);
            form->addRow(caption, field.row);
            contentFields_.append(field);
        };
        // Размер текста — общее поле подписи и плитки: у подписи числа нет ни на одном уровне,
        // тогда показано то, что подбирает рендер по высоте ячейки (решение владельца 29.11).
        addContentField(QStringLiteral("textSize"), QStringLiteral("TextSize"), tr("Text size:"),
                        FieldKind::Pixels, {}, true);
        addContentField("textWeight", "TextWeight", tr("Bold text"), FieldKind::Choice,
                        {{tr("Yes"), remoteSchema::kWeightBold}, {tr("No"), remoteSchema::kWeightNormal}});
        addContentField("radius", "Radius", tr("Radius:"), FieldKind::Fraction, {});
        addContentField(QStringLiteral("content"), QStringLiteral("Content"), tr("Content:"),
                        FieldKind::Choice,
                        {{tr("Icon and text"), QStringLiteral("icon-text")},
                         {tr("Only text"), QStringLiteral("text")},
                         {tr("Only icon"), QStringLiteral("icon")}});
        addContentField(QStringLiteral("iconPosition"), QStringLiteral("IconPosition"), tr("Icon position:"),
                        FieldKind::Choice,
                        {{tr("Above the text"), QStringLiteral("top")},
                         {tr("Left of the text"), QStringLiteral("left")}});
        addContentField(QStringLiteral("textLines"), QStringLiteral("TextLines"), tr("Lines:"),
                        FieldKind::Choice,
                        {{tr("1 line"), QStringLiteral("1")}, {tr("2 lines"), QStringLiteral("2")}});
        addContentField(QStringLiteral("iconSize"), QStringLiteral("IconSize"), tr("Icon size:"),
                        FieldKind::Fraction, {});
        addContentField(QStringLiteral("textAlign"), QStringLiteral("TextAlign"), tr("Text align:"),
                        FieldKind::Choice,
                        {{tr("Center"), QStringLiteral("center")},
                         {tr("Left"), QStringLiteral("left")},
                         {tr("Right"), QStringLiteral("right")}});

    };
    addContentRows(contentForm_, QStringLiteral("zone"), TileLevel::Zone);

    actionPanel_ = new QWidget(this);
    auto* actions = new QFormLayout(actionPanel_);
    actions->setContentsMargins(0, 0, 0, 0);
    actions->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    actions->setLabelAlignment(Qt::AlignRight | Qt::AlignVCenter);
    actions->setHorizontalSpacing(8);
    actions->setVerticalSpacing(6);
    actionBox_ = new QComboBox(this);
    actionBox_->setObjectName("zoneAction");
    actionBox_->addItem(tr("Display only"), "none");
    actionBox_->addItem(tr("Assign a command"), "key");
    actionBox_->addItem(tr("Open a screen"), "goto");
    actionBox_->addItem(tr("Previous page"), "previous");
    actionBox_->addItem(tr("Next page"), "next");
    actionBox_->addItem(tr("System button"), "system");
    actions->addRow(tr("On click:"), actionBox_);
    commandBox_ = new QComboBox(this);
    commandBox_->setObjectName("zoneCommand");
    commandBox_->setEditable(true);
    actions->addRow(tr("Button:"), commandBox_);
    targetBox_ = new QComboBox(this);
    actions->addRow(tr("Open screen:"), targetBox_);
    buttonBox_ = new QComboBox(this);
    actions->addRow(tr("Physical button:"), buttonBox_);
    buttonBox_->setToolTip(tr("For a side cell, choose the physical button next to the screen that activates it."));
    buttonForm_->addRow(actionPanel_);
    for (auto* box : {actionBox_, commandBox_, targetBox_, buttonBox_})
        connect(box, qOverload<int>(&QComboBox::activated), this, [this] { applyAction(); });
    connect(commandBox_->lineEdit(), &QLineEdit::editingFinished, this, &ZoneEditorDialog::applyAction);

    zonesLayout->addWidget(buttonGroup);
    zonesLayout->addWidget(geometryGroup);
    // Группы «Плитки» и «Содержимое ячейки» создаются здесь, но добавляются к вкладке
    // «Экраны» ниже: это стилика ячеек экрана, на вкладке «Зоны» их больше нет
    // (решение владельца 08.12.2026: «все больше ничего можно не показывать»).

    // Вкладка «Экраны»
    auto* screensPage = new QWidget(this);
    auto* screensLayout = new QVBoxLayout(screensPage);
    screensLayout->setContentsMargins(0, 12, 0, 0);
    screensLayout->setSpacing(10);
    addTabPage(screensPage, tr("Screens"));
    connect(tabs, &QTabWidget::currentChanged, this, [this](int index) {
        // Верхние вкладки задают слой холста: «Корпус» — корпус, «Экраны» — открытый экран.
        if (index == 0) showLayer(0);
        else if (index == 1 && hasLayer() && layer().body() && layers_.size() > 1) showLayer(1);
        refreshCheck();
    });

    auto* screensHint = new QLabel(tr("Pick a screen: it is shown on the left instead of the remote photo, and its zones can be moved and resized right there. Every zone is independent."), this);
    screensHint->setWordWrap(true);
    screensHint->setObjectName("pageMeta");
    screensLayout->addWidget(screensHint);

    screenList_ = new QListWidget(this);
    screenList_->setObjectName("zoneScreenList");
    screenList_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed); // высоту задаёт число экранов, см. refreshScreens()
    connect(screenList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && row + 1 < layers_.size() && row + 1 != current_) showLayer(row + 1);
    });
    screensLayout->addWidget(screenList_);

    // Кнопки под списком: новый экран (черновик с живым просмотром) и удаление выбранного.
    addScreenButton_ = new QPushButton(tr("Add screen"), this);
    addScreenButton_->setObjectName("zoneAddScreen");
    addScreenButton_->setIcon(icons::make(icons::Icon::Plus));
    addScreenButton_->setToolTip(tr("Shows a new screen right away; its parameters below change it live. It is written to the remote only after “Create screen”."));
    connect(addScreenButton_, &QPushButton::clicked, this, &ZoneEditorDialog::beginNewScreen);
    removeScreenButton_ = new QPushButton(tr("Remove"), this);
    removeScreenButton_->setObjectName("zoneRemoveScreen");
    connect(removeScreenButton_, &QPushButton::clicked, this, &ZoneEditorDialog::removeScreen);
    auto* listButtons = new QHBoxLayout;
    listButtons->setSpacing(6);
    listButtons->addWidget(addScreenButton_);
    listButtons->addWidget(removeScreenButton_);
    listButtons->addStretch(1);
    screensLayout->addLayout(listButtons);

    // «Экран»: тип и кнопки «Создать/Отмена» черновика. У существующего экрана править тут
    // нечего, поэтому группа видна только у черновика (refreshScreens()).
    const QString thisScreenScope = tr("This screen");
    const QString allScreensScope = tr("All screens");
    auto* screenRoleGroup = new AccordionGroup(tr("New screen"), this);
    screenRoleGroup->setObjectName("zoneScreenGroup");
    screenRoleGroup->setCard(thisScreenScope);
    screenRoleGroup_ = screenRoleGroup;
    screensLayout->addWidget(screenRoleGroup);
    QFormLayout* const screenForm = screenRoleGroup->form();

    // Разделы вкладки (вариант A, решение владельца 08.12.2026): список экранов вверху, под ним
    // сегменты «Макет / Вид / Надписи / Плитки»; открыт один раздел, длинной прокрутки нет.
    // «Ячейка» — исключения для выделенной на холсте ячейки; кнопка видна, только пока она выделена.
    auto* sectionBar = new QWidget(this);
    sectionBar->setObjectName("zoneSections");
    sectionBar->setAttribute(Qt::WA_StyledBackground, true);
    auto* sectionRow = new QHBoxLayout(sectionBar);
    sectionRow->setContentsMargins(3, 3, 3, 3);
    sectionRow->setSpacing(2);
    screensLayout->addWidget(sectionBar);
    const QStringList sectionTitles = {tr("Layout"), tr("Look"), tr("Labels"), tr("Tiles"), tr("Cell")};
    for (int i = 0; i < sectionTitles.size(); ++i) {
        auto* button = new QPushButton(sectionTitles[i], sectionBar);
        button->setObjectName(QStringLiteral("zoneSection%1").arg(i));
        button->setProperty("segment", true);
        button->setCheckable(true);
        button->setAutoExclusive(true); // кнопки одного родителя: отмечена одна
        button->setFocusPolicy(Qt::TabFocus);
        connect(button, &QPushButton::clicked, this, [this, i] { showScreenSection(i); });
        sectionRow->addWidget(button, 1);
        sectionButtons_.append(button);
        auto* page = new QWidget(this);
        page->setObjectName(QStringLiteral("zoneSectionPage%1").arg(i));
        auto* pageBox = new QVBoxLayout(page);
        pageBox->setContentsMargins(0, 0, 0, 0);
        pageBox->setSpacing(10);
        screensLayout->addWidget(page);
        screenPages_.append(page);
    }
    sectionButtons_.last()->hide();
    const auto pageLayout = [this](int page) { return static_cast<QVBoxLayout*>(screenPages_[page]->layout()); };

    // Настройки открытого экрана доступны, только когда на холсте экран, а не корпус (UI5):
    // группы-карточки отключаются целиком — в Qt отключённый родитель отключает и детей.
    // Метка в заголовке карточки — на что действует правка: «этот экран» или «все экраны».
    const auto addScreenGroup = [this, &pageLayout](int page, const QString& title, const char* name,
                                                    const QString& scope = QString(), bool all = false) {
        auto* box = new AccordionGroup(title, this);
        box->setObjectName(QLatin1String(name));
        box->setCard(scope, all);
        pageLayout(page)->addWidget(box);
        return std::pair{box, box->form()};
    };
    const auto [tilesAreaGroup, tilesAreaForm] = addScreenGroup(0, tr("Tile area"), "zoneTilesAreaGroup", thisScreenScope);
    const auto [backgroundGroup, backgroundForm] = addScreenGroup(1, tr("Background"), "zoneBackgroundGroup", thisScreenScope);
    const auto [headerGroup, headerForm] = addScreenGroup(1, tr("Header"), "zoneHeaderGroup");
    const auto [footerGroup, footerForm] = addScreenGroup(1, tr("Footer"), "zoneFooterGroup");
    // Вид плиток: флажок «свой на этом экране» и под ним поля — либо экрана (`cell`), либо
    // общие пульта (`tiles`), как у области плиток: общее или своё (решение владельца 08.12.2026).
    const auto [tilesModeGroup, tilesModeForm] = addScreenGroup(3, tr("Tile look"), "zoneTilesModeGroup");
    const auto [tilesGroup, tilesForm] = addScreenGroup(3, tr("Tiles of this screen"), "zoneTilesGroup", thisScreenScope);
    screenTilesGroup_ = tilesGroup;
    ownTilesCheck_ = new QCheckBox(tr("Own tile look on this screen"), this);
    ownTilesCheck_->setObjectName("zoneOwnTiles");
    ownTilesCheck_->setToolTip(tr("Enable to style all tiles on this screen together. Disable to use the common tile settings."));
    connect(ownTilesCheck_, &QCheckBox::toggled, this, &ZoneEditorDialog::toggleOwnTiles);
    // Флажок один в заголовке карточки (как «Своя шапка»): карточка остаётся строкой.
    tilesModeGroup->setShowTitle(false);
    tilesModeGroup->setHeaderWidget(ownTilesCheck_);
    tilesModeGroup->setExpanded(false);
    Q_UNUSED(tilesModeForm)
    // Одна надпись на строку (решение владельца 08.12.2026): подпись группы не дублирует
    // чекбокс «Своя шапка/подвал на этом экране» — в заголовке остаётся только чекбокс.
    headerGroup->setShowTitle(false);
    footerGroup->setShowTitle(false);
    headerGroup->setClickExpands(false);
    footerGroup->setClickExpands(false);

    // «Экран»: тип экрана (правится только у черновика нового экрана) и подсказка о перекрытых картинками.
    roleBox_ = new QComboBox(this);
    roleBox_->setObjectName("zoneScreenRole");
    // Названия те же, что у экранов в списке (по фиксированной таблице ролей).
    for (const auto& r : screenRoles()) {
        roleBox_->addItem(RemoteView::screenModeName(roleText(r.role)), roleText(r.role));
    }
    roleBox_->setToolTip(tr("The type of a screen is chosen when it is created."));
    connect(roleBox_, qOverload<int>(&QComboBox::activated), this, [this] {
        if (!hasLayer() || !layer().draft) return;
        layer().role = roleBox_->currentData().toString();
        updateScreenBackdrop(); // заголовок экрана следует за выбранным типом
    });
    screenForm->addRow(tr("Screen type:"), roleBox_);
    // Плитки экрана: колонки × ряды применяются сразу, число плиток = колонки × ряды.
    arrangeColsBox_ = new QSpinBox(this);
    arrangeRowsBox_ = new QSpinBox(this);
    arrangeColsBox_->setObjectName("zoneColumns");
    arrangeRowsBox_->setObjectName("zoneRows");
    for (auto* box : {arrangeColsBox_, arrangeRowsBox_}) {
        box->setRange(1, 12);
        box->setToolTip(tr("Tiles of this screen are laid out as columns × rows right away; undo restores the old layout."));
        connect(box, qOverload<int>(&QSpinBox::valueChanged), this, &ZoneEditorDialog::applyGrid);
    }
    auto* arrangeRow = new QHBoxLayout;
    arrangeRow->setSpacing(6);
    arrangeRow->addWidget(arrangeColsBox_);
    arrangeRow->addWidget(new QLabel(QStringLiteral("×"), this));
    arrangeRow->addWidget(arrangeRowsBox_);
    arrangeRow->addStretch(1);
    tilesAreaForm->addRow(tr("Columns × rows:"), arrangeRow);
    gapBox_ = new QDoubleSpinBox(this);
    gapBox_->setObjectName("zoneGap");
    gapBox_->setDecimals(1);
    gapBox_->setRange(0, 40);
    gapBox_->setSingleStep(1);
    gapBox_->setToolTip(tr("Space between tiles and around them, in screen units. Tiles are laid out again right away."));
    connect(gapBox_, &QDoubleSpinBox::valueChanged, this, &ZoneEditorDialog::applyGrid); // сразу, правки сливаются в одну
    tilesAreaForm->addRow(tr("Tile gap:"), gapBox_);
    ownAreaCheck_ = new QCheckBox(tr("Own tile area for this screen"), this);
    ownAreaCheck_->setObjectName("zoneOwnArea");
    ownAreaCheck_->setToolTip(tr("Off: the tile area is common to all screens of the remote, and moving it moves the tiles "
                                 "on every screen without an own area. On: the area of this screen only, for example "
                                 "narrower because of side panels."));
    connect(ownAreaCheck_, &QCheckBox::toggled, this, &ZoneEditorDialog::setOwnArea);
    tilesAreaForm->addRow(ownAreaCheck_);
    auto* ownAreaHint = new QLabel(tr("Off: the area is common to all screens of the remote."), this);
    ownAreaHint->setObjectName("pageMeta");
    ownAreaHint->setWordWrap(true);
    tilesAreaForm->addRow(ownAreaHint);

    // Поле цвета: строка ввода и кнопка выбора; правка применяется по завершении ввода.
    // Ввод цвета сразу виден на экране (live), в файл он пишется по завершении ввода (apply).
    const auto colourRow = [this](QLineEdit*& input, const QString& name, const char* fallback,
                                  const std::function<void()>& apply, const std::function<void(const QString&)>& live) {
        input = new QLineEdit(this);
        input->setObjectName(name);
        if (fallback != nullptr) input->setPlaceholderText(QString::fromLatin1(fallback));
        QLineEdit* field = input;
        connect(field, &QLineEdit::editingFinished, this, apply);
        connect(field, &QLineEdit::textChanged, this, live);
        auto* pick = new QPushButton(tr("Pick…"), this);
        connect(pick, &QPushButton::clicked, this, [this, field, fallback, apply] {
            const QString before = field->text();
            const QString current = before.trimmed();
            const QColor start(!current.isEmpty() ? current : fallback != nullptr ? QString::fromLatin1(fallback) : QStringLiteral("#ffffff"));
            QColorDialog dialog(start, this);
            // Цвет под курсором диалога сразу виден на экране; «Отмена» возвращает прежний.
            connect(&dialog, &QColorDialog::currentColorChanged, field, [field](const QColor& c) { field->setText(c.name()); });
            if (dialog.exec() == QDialog::Accepted && dialog.selectedColor().isValid()) {
                field->setText(dialog.selectedColor().name());
                apply();
            } else {
                field->setText(before);
            }
        });
        auto* row = new QHBoxLayout;
        row->setSpacing(6);
        row->addWidget(field, 1);
        row->addWidget(pick);
        return std::pair{row, pick};
    };
    // Поле картинки: путь от папки ресурсов и выбор файла.
    const auto imageRow = [this](QLineEdit*& input, const QString& name, const std::function<void()>& apply) {
        input = new QLineEdit(this);
        input->setObjectName(name);
        input->setPlaceholderText(tr("none"));
        QLineEdit* field = input;
        connect(field, &QLineEdit::editingFinished, this, apply);
        auto* browse = new QPushButton(tr("Browse…"), this);
        connect(browse, &QPushButton::clicked, this, [this, field, apply] {
            if (browseImage(field)) apply();
        });
        auto* row = new QHBoxLayout;
        row->setSpacing(6);
        row->addWidget(field, 1);
        row->addWidget(browse);
        return std::pair{row, browse};
    };
    const auto screenColour = [this](QLineEdit*& input, const QStringList& keys) {
        return [this, &input, keys] {
            if (const auto value = colourValue(input)) setScreenField(keys, *value);
        };
    };
    const auto screenLive = [this](const QStringList& keys) {
        return [this, keys](const QString& text) { previewScreenField(keys, text); };
    };
    const auto screenImage = [this](QLineEdit*& input, const QStringList& keys) {
        return [this, &input, keys] {
            if (const auto value = imageValue(input)) setScreenField(keys, *value);
        };
    };
    const auto [bgColourRow, bgColourPick] = colourRow(backgroundColorEdit_, "zoneBackgroundColor", kDefaultBackground,
        screenColour(backgroundColorEdit_, {QStringLiteral("background"), QStringLiteral("color")}),
        screenLive({QStringLiteral("background"), QStringLiteral("color")}));
    backgroundForm->addRow(tr("Background colour:"), bgColourRow);
    const auto [bgImageRow, bgImageBrowse] = imageRow(backgroundImageEdit_, "zoneBackgroundImage",
        screenImage(backgroundImageEdit_, {QStringLiteral("background"), QStringLiteral("image")}));
    backgroundForm->addRow(tr("Background picture:"), bgImageRow);
    // Зоны фона: шапка и подвал (высота + цвет); между ними — тело для плиток (цвет — background.color).
    // Пустой цвет зоны — зона прозрачна. UI6: поля пишут в `screen.regions.<зона>` (флажок
    // «своя шапка/подвал»), первая запись переносит v1-полосу `background.<зона>` целиком.
    const auto heightRow = [this](QDoubleSpinBox*& box, const QString& name, const QString& zone) {
        box = new QDoubleSpinBox(this);
        box->setObjectName(name);
        box->setDecimals(1);
        box->setRange(0, 400);
        box->setSpecialValueText(tr("none"));
        box->setToolTip(tr("Height in screen units. The zone stays in place when tiles scroll."));
        QDoubleSpinBox* field = box;
        connect(field, &QDoubleSpinBox::editingFinished, this, [this, field, zone] {
            setScreenBandField(zone, {QStringLiteral("height")}, zoneEditing::round2(field->value()),
                               zone == QLatin1String("header") ? tr("Change header") : tr("Change footer"));
        });
        return field;
    };
    const auto zoneColour = [&](QLineEdit*& input, const QString& name, const QString& zone) {
        const QStringList keys{QStringLiteral("regions"), zone, QStringLiteral("color")};
        return colourRow(input, name, nullptr,
            [this, &input, zone] {
                if (const auto value = colourValue(input))
                    setScreenBandField(zone, {QStringLiteral("color")}, *value,
                                       zone == QLatin1String("header") ? tr("Change header") : tr("Change footer"));
            },
            screenLive(keys));
    };
    const auto zoneRow = [&](QDoubleSpinBox* height, const std::pair<QHBoxLayout*, QPushButton*>& colour) {
        auto* row = new QHBoxLayout;
        row->setSpacing(6);
        if (height != nullptr) row->addWidget(height);
        row->addLayout(colour.first, 1);
        return row;
    };
    // UI6 п. 2: флажок «своя шапка/подвал» — куда пишут поля группы. Сам ключ не создаёт
    // (решение владельца 08.12): ключ появляется при первой правке поля; состояние при
    // открытии выводится из наличия ключей экрана.
    // Строка «подпись + поле» формы: вся строка скрывается целиком (решение владельца
    // 08.12.2026: поля своей шапки/подвала видны только при поставленном флажке).
    const auto bandRow = [](QFormLayout* form, const QString& caption, QLayout* row) {
        QWidget* host = form->parentWidget();
        auto* label = new QLabel(caption, host);
        label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        auto* widget = new QWidget(host);
        widget->setLayout(row);
        form->addRow(label, widget);
        return std::pair{label, widget};
    };
    ownHeaderCheck_ = new QCheckBox(tr("Own header on this screen"), this);
    ownHeaderCheck_->setObjectName("zoneOwnHeader");
    ownHeaderCheck_->setToolTip(tr("On: the fields below write the header of this screen (screen.regions.header). "
                                   "Off: the screen takes the header of the remote."));
    // Чекбокс «своя шапка» — единственный в заголовке и он же раскрывает настройки (08.12.2026).
    connect(ownHeaderCheck_, &QCheckBox::toggled, this, [this, headerGroup](bool on) {
        toggleOwnBand(true, on);
        headerGroup->setExpanded(on);
        refreshScopeGroups();
    });
    // Галочка в заголовке группы: видна без раскрытия (решение владельца 08.12.2026).
    headerGroup->setHeaderWidget(ownHeaderCheck_);
    heightRow(headerHeightBox_, "zoneHeaderHeight", QStringLiteral("header"));
    const auto headerColour = zoneColour(headerColorEdit_, "zoneHeaderColor", QStringLiteral("header"));
    headerColorEdit_->setPlaceholderText(tr("transparent"));
    const auto [headerRowLabel, headerRowWidget] =
        bandRow(headerForm, tr("Header:"), zoneRow(headerHeightBox_, headerColour));
    ownFooterCheck_ = new QCheckBox(tr("Own footer on this screen"), this);
    ownFooterCheck_->setObjectName("zoneOwnFooter");
    ownFooterCheck_->setToolTip(tr("On: the fields below write the footer of this screen (screen.regions.footer). "
                                   "Off: the screen takes the footer of the remote."));
    connect(ownFooterCheck_, &QCheckBox::toggled, this, [this, footerGroup](bool on) {
        toggleOwnBand(false, on);
        footerGroup->setExpanded(on);
        refreshScopeGroups();
    });
    footerGroup->setHeaderWidget(ownFooterCheck_);
    heightRow(footerHeightBox_, "zoneFooterHeight", QStringLiteral("footer"));
    const auto footerColour = zoneColour(footerColorEdit_, "zoneFooterColor", QStringLiteral("footer"));
    footerColorEdit_->setPlaceholderText(tr("transparent"));
    const auto [footerRowLabel, footerRowWidget] =
        bandRow(footerForm, tr("Footer:"), zoneRow(footerHeightBox_, footerColour));
    const auto [headerImageRow, headerImageBrowse] = imageRow(headerImageEdit_, "zoneHeaderImage",
        [this] {
            if (const auto value = imageValue(headerImageEdit_))
                setScreenBandField(QStringLiteral("header"), {QStringLiteral("image")}, *value, tr("Change header"));
        });
    const auto [headerPictureLabel, headerPictureWidget] =
        bandRow(headerForm, tr("Header picture:"), headerImageRow);
    const auto [footerImageRow, footerImageBrowse] = imageRow(footerImageEdit_, "zoneFooterImage",
        [this] {
            if (const auto value = imageValue(footerImageEdit_))
                setScreenBandField(QStringLiteral("footer"), {QStringLiteral("image")}, *value, tr("Change footer"));
        });
    const auto [footerPictureLabel, footerPictureWidget] =
        bandRow(footerForm, tr("Footer picture:"), footerImageRow);
    ownHeaderRows_ = {headerRowLabel, headerRowWidget, headerPictureLabel, headerPictureWidget};
    ownFooterRows_ = {footerRowLabel, footerRowWidget, footerPictureLabel, footerPictureWidget};
    // Служебные надписи (решение владельца 08.12.2026, уточнено дважды за день): настройка
    // по-экранно; без карточки — между разделами линия-разделитель (qss). Чекбокс стоит
    // ПЕРЕД подписью: отмечен — поля строки активны, снят — поля неактивны. Цвет текста
    // (panel.text) красит надписи этого экрана и боковые ячейки.
    // Вариант A (08.12.2026): у каждой надписи своя карточка — флажок с названием в заголовке,
    // под ним положение и размер шрифта; выключенная надпись остаётся одной строкой. Общий цвет
    // текста и «Применить ко всем» — отдельной карточкой после четырёх надписей (zoneServiceGroup).
    QList<QGroupBox*> labelCards;
    QList<QFormLayout*> labelForms;
    for (int i = 0; i < serviceItems().size(); ++i) {
        const ServiceItem& item = serviceItems()[i];
        auto* card = new AccordionGroup(tr(item.title), this);
        card->setObjectName(QStringLiteral("zoneService") + item.ids.first() + QStringLiteral("Group"));
        card->setCard(thisScreenScope);
        card->setShowTitle(false); // название — текст флажка в заголовке, без дубля
        pageLayout(2)->addWidget(card);
        labelCards.append(card);
        labelForms.append(card->form());
    }
    const auto [serviceGroup, serviceForm] = addScreenGroup(2, tr("All labels"), "zoneServiceGroup", thisScreenScope);
    for (int i = 0; i < serviceItems().size(); ++i) {
        const ServiceItem& item = serviceItems()[i];
        ServiceControls controls;
        QFormLayout* const labelForm = labelForms[i];
        // Флажок с названием в заголовке карточки: отмечен — надпись на экране, поля активны.
        controls.check = new QCheckBox(tr(item.title), this);
        controls.check->setObjectName(QStringLiteral("zoneService") + item.ids.first());
        controls.check->setToolTip(tr("The label is added to this screen; unchecking removes it from this screen only."));
        connect(controls.check, &QCheckBox::toggled, this, [this, i](bool on) { setServiceScreen(i, on); });
        static_cast<AccordionGroup*>(labelCards[i])->setHeaderWidget(controls.check);
        // Поля строки: положение X/Y/W/H и размер шрифта (`textSize` ячейки, 0 — авто;
        // каскад resolveFont главнее общего `fonts` пульта). До отметки чекбокса — неактивны.
        auto* placeRow = new QWidget(this);
        placeRow->setObjectName(QStringLiteral("zoneService") + item.ids.first() + QStringLiteral("Place"));
        // Сетка 2×2 и строка размера отдельно: в одну горизонтальную строку X/Y/Ш/В/размер
        // не помещались — spinbox-ы сжимались и цифры обрезались (владелец 08.12.2026).
        auto* placeLayout = new QGridLayout(placeRow);
        placeLayout->setContentsMargins(0, 0, 0, 0);
        placeLayout->setHorizontalSpacing(6);
        placeLayout->setVerticalSpacing(4);
        QDoubleSpinBox** boxes[4] = {&controls.x, &controls.y, &controls.w, &controls.h};
        const char* axes[4] = {"X", "Y", "W", "H"};
        // Подписи полей как у «Положение и размер»: X:, Y:, Ш:, В: — сразу видно, где что
        // (владелец 08.12.2026: без подписей непонятно, какая цифра за что).
        const QString captions[4] = {QStringLiteral("X:"), QStringLiteral("Y:"), tr("W:"), tr("H:")};
        for (int k = 0; k < 4; ++k) {
            auto* axisLabel = new QLabel(captions[k], this);
            axisLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            placeLayout->addWidget(axisLabel, k / 2, (k % 2) * 2);
            auto* box = new QDoubleSpinBox(this);
            box->setObjectName(QStringLiteral("zoneService") + item.ids.first() + QLatin1String(axes[k]));
            box->setDecimals(1);
            box->setRange(0, 1000);
            box->setSingleStep(1);
            // Компактная ширина: иначе spinbox-ы растягиваются на всю панель и строка
            // превращается в полосу пустых полей (замечание владельца 08.12.2026).
            box->setMaximumWidth(88);
            box->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
            box->setToolTip(k < 2 ? tr("Position on this screen, in screen units.")
                                  : tr("Size on this screen, in screen units."));
            connect(box, &QDoubleSpinBox::editingFinished, this, [this, i] { setServicePlace(i); });
            placeLayout->addWidget(box, k / 2, (k % 2) * 2 + 1);
            *boxes[k] = box;
        }
        auto* sizeCaption = new QLabel(tr("Text size:"), this);
        sizeCaption->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        placeLayout->addWidget(sizeCaption, 2, 0);
        controls.size = new QSpinBox(this);
        controls.size->setObjectName(QStringLiteral("zoneService") + item.ids.first() + QStringLiteral("Size"));
        controls.size->setRange(0, harmony::app::remoteSchema::kTextSizeMax);
        controls.size->setSpecialValueText(tr("auto"));
        controls.size->setSuffix(QStringLiteral(" px"));
        controls.size->setMaximumWidth(88);
        controls.size->setToolTip(tr("Text size of this label on this screen. auto — the shared size of the remote."));
        // Применение сразу (владелец 08.12.2026): valueChanged вместо ожидания Enter или
        // потери фокуса; запись в историю отменяемая — одна на серию правок (merge-ключ).
        // editingFinished не подключен: после setValue(0) refresh возвращает в поле
        // унаследованный размер, и повторная запись по Enter закрепила бы его как явный.
        connect(controls.size, &QSpinBox::valueChanged, this, [this, i] { setServiceSize(i); });
        // Показывает эффективный размер (свой `textSize` либо унаследованный от пульта);
        // правый клик — «Авто»: снять свой размер и снова наследовать (владелец 08.12.2026:
        // отдельный индикатор рядом с полем был лишним).
        controls.size->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(controls.size, &QSpinBox::customContextMenuRequested, this,
                [this, i](const QPoint& pos) {
                    QSpinBox* box = serviceControls_[i].size;
                    QMenu menu(box);
                    QAction* autoAction = menu.addAction(tr("Auto (remote's text size)"));
                    autoAction->setToolTip(tr("Remove this label's own size; the text inherits the remote's size."));
                    if (menu.exec(box->mapToGlobal(pos)) == autoAction) box->setValue(0);
                });
        placeLayout->addWidget(controls.size, 2, 1);
        placeLayout->setColumnStretch(1, 1);
        placeLayout->setColumnStretch(3, 1);
        placeRow->setEnabled(false); // refreshServices включает при отмеченном чекбоксе
        labelForm->addRow(placeRow);
        controls.row = placeRow;
        serviceControls_.append(controls);
    }
    const auto [panelTextRow, panelTextPick] = colourRow(panelTextEdit_, "zonePanelText", "#ffffff",
        screenColour(panelTextEdit_, {QStringLiteral("panel"), QStringLiteral("text")}),
        screenLive({QStringLiteral("panel"), QStringLiteral("text")}));
    panelTextEdit_->setToolTip(tr("Colour of the text drawn on the screen: title, page, clock, battery and the names "
                                  "of the buttons next to the screen. Pick a dark colour for a light header on the background picture."));
    serviceForm->addRow(tr("Text colour:"), panelTextRow);
    Q_UNUSED(panelTextPick)
    // П. 2.4 (владелец 08.12.2026): значения надписей задаются сразу для всех экранов;
    // исключения — последующая правка на конкретном экране.
    auto* applyAllButton = new QPushButton(tr("Apply to all screens"), this);
    applyAllButton->setObjectName("zoneServiceApplyAll");
    applyAllButton->setToolTip(tr("Copy the checkboxes and values of the open screen's labels to every screen; "
                                  "a screen can still be adjusted on its own afterwards (an exception)."));
    connect(applyAllButton, &QPushButton::clicked, this, &ZoneEditorDialog::applyServicesToAll);
    serviceForm->addRow(applyAllButton);
    // «Плитки» экрана (UI7): ключи `cell` открытого экрана — экран перекрывает пульт
    // Каскад для всех плиток: `cell` экрана → `tiles` пульта.
    addTileStyleRows(tilesForm, QStringLiteral("screenTile"), TileLevel::Screen, screenTileFields_);
    addContentRows(tilesForm, QStringLiteral("screenTile"), TileLevel::Screen);
    const auto [panelColourRow, panelColourPick] = colourRow(panelColorEdit_, "zonePanelColor", nullptr,
        screenColour(panelColorEdit_, {QStringLiteral("panel"), QStringLiteral("color")}),
        screenLive({QStringLiteral("panel"), QStringLiteral("color")}));
    panelColorEdit_->setPlaceholderText(tr("darker than the background"));
    panelColorEdit_->setToolTip(tr("Colour of the screen panels (bands, side panels, rings). Screens built from pictures have them drawn on the pictures."));
    backgroundForm->addRow(tr("Panel colour:"), panelColourRow);
    centerLastRowCheck_ = new QCheckBox(tr("Centre an incomplete last row of tiles"), this);
    centerLastRowCheck_->setObjectName("zoneCenterLastRow");
    connect(centerLastRowCheck_, &QCheckBox::toggled, this, [this](bool on) {
        setScreenField({QStringLiteral("centerLastRow")}, on ? QJsonValue(true) : QJsonValue(QJsonValue::Undefined));
    });
    tilesAreaForm->addRow(centerLastRowCheck_);
    // Что из оформления перекрыто картинками — пояснение сверху раздела «Вид».
    screenHint_ = new QLabel(this);
    screenHint_->setObjectName("pageMeta");
    screenHint_->setWordWrap(true);
    pageLayout(1)->insertWidget(0, screenHint_);

    // У плитки индивидуальна только подпись.
    pageLayout(4)->addWidget(coloursGroup_);
    pageLayout(4)->addWidget(contentGroup);
    auto* cellCaptionGroup = new AccordionGroup(tr("Cell caption"), this);
    cellCaptionGroup_ = cellCaptionGroup;
    cellCaptionGroup->setObjectName("zoneCellCaptionGroup");
    cellCaptionGroup->setCard(tr("Selected cell"));
    cellCaptionGroup->form()->addRow(tr("Caption:"), zoneLabel_.row);
    pageLayout(4)->addWidget(cellCaptionGroup);
    // Группы отключаются на корпусе целиком (UI5); поле роли черновика внутри «Экрана»
    // включается поштучно в refreshScreens() — в этот список оно не входит.
    screenGroups_ = {tilesAreaGroup, tilesModeGroup, tilesGroup, backgroundGroup, headerGroup, footerGroup, serviceGroup};
    for (QGroupBox* card : labelCards) screenGroups_.append(card);
    // UI6: поля «своей» шапки/подвала включаются только при поставленном флажке группы.
    ownHeaderFields_ = {headerHeightBox_, headerColorEdit_, headerColour.second, headerImageEdit_, headerImageBrowse};
    ownFooterFields_ = {footerHeightBox_, footerColorEdit_, footerColour.second, footerImageEdit_, footerImageBrowse};
    // Черновик нового экрана: записать или отбросить.
    draftPanel_ = new QWidget(this);
    auto* draftLayout = new QHBoxLayout(draftPanel_);
    draftLayout->setContentsMargins(0, 4, 0, 0);
    draftLayout->setSpacing(6);
    auto* createButton = new QPushButton(tr("Create screen"), this);
    createButton->setObjectName("zoneCreateScreen");
    connect(createButton, &QPushButton::clicked, this, &ZoneEditorDialog::createNewScreen);
    auto* cancelButton = new QPushButton(tr("Cancel"), this);
    connect(cancelButton, &QPushButton::clicked, this, &ZoneEditorDialog::cancelNewScreen);
    draftLayout->addWidget(createButton, 1);
    draftLayout->addWidget(cancelButton);
    draftPanel_->hide();
    screenForm->addRow(draftPanel_);
    screensLayout->addStretch(1); // свободное место внизу вкладки, а не в списке экранов
    showScreenSection(0);         // открыт «Макет»

    // Вкладка «Пульт»: поля profile.json, общие для всего пульта. Каждое поле сразу пишется в файл.
    auto* remotePage = new QWidget(this);
    auto* remoteLayout = new QVBoxLayout(remotePage);
    remoteLayout->setContentsMargins(0, 12, 0, 0);
    remoteLayout->setSpacing(10);
    addTabPage(remotePage, tr("Parameters"));
    // Две карточки (вариант A, 08.12.2026): «Пульт» — имя, подключение, касание; «Текст и листание» —
    // способ листания и шрифт. Метка «все экраны»: поля общие для всего пульта.
    auto* remoteCard = new AccordionGroup(tr("Remote"), this);
    remoteCard->setObjectName("zoneRemoteCard");
    remoteCard->setCard(tr("All screens"), true);
    remoteLayout->addWidget(remoteCard);
    auto* displayCard = new AccordionGroup(tr("Text and paging"), this);
    displayCard->setObjectName("zoneDisplayCard");
    displayCard->setCard(tr("All screens"), true);
    remoteLayout->addWidget(displayCard);
    QFormLayout* remoteForm = remoteCard->form();
    nameEdit_ = new QLineEdit(this);
    nameEdit_->setObjectName("zoneRemoteName");
    connect(nameEdit_, &QLineEdit::editingFinished, this, [this] {
        const QString name = nameEdit_->text().trimmed();
        if (name.isEmpty()) {
            note(tr("The name of the remote cannot be empty."));
            refreshRemote();
            return;
        }
        setRemoteField({QStringLiteral("name")}, name);
    });
    remoteForm->addRow(tr("Name:"), nameEdit_);
    driverBox_ = new QComboBox(this);
    driverBox_->setObjectName("zoneDriver");
    for (const auto id : harmony::kLinkNames) driverBox_->addItem(driverTitle(fromView(id)), fromView(id));
    driverBox_->setToolTip(tr("How the program talks to the remote."));
    connect(driverBox_, qOverload<int>(&QComboBox::activated), this, [this] {
        setRemoteField({QStringLiteral("connection"), QStringLiteral("driver")}, driverBox_->currentData().toString());
    });
    remoteForm->addRow(tr("Connection:"), driverBox_);
    touchCheck_ = new QCheckBox(tr("Touch screen"), this);
    touchCheck_->setObjectName("zoneTouch");
    touchCheck_->setToolTip(tr("Tiles on the screen react to clicks. Without a touch screen they are chosen with the buttons next to the screen."));
    connect(touchCheck_, &QCheckBox::toggled, this, [this](bool on) {
        setRemoteField({QStringLiteral("capabilities"), QStringLiteral("touch")}, on);
    });
    remoteForm->addRow(touchCheck_);
    // П. 1.5 (владелец 08.12.2026): способ листания экрана и направление. Значение пишется
    // в `display.navigation`; предпросмотр редактора статичен, поле остаётся для программы.
    remoteForm = displayCard->form(); // дальше — вторая карточка
    navModeBox_ = new QComboBox(this);
    navModeBox_->setObjectName("zoneNavMode");
    navModeBox_->addItem(tr("By pages"), QStringLiteral("pages"));
    navModeBox_->addItem(tr("Scrolling"), QStringLiteral("scroll"));
    navModeBox_->setToolTip(tr("How the screen changes: by pages or by scrolling. The preview stays static; the value is written to the profile."));
    connect(navModeBox_, qOverload<int>(&QComboBox::activated), this, [this] {
        setRemoteField({QStringLiteral("display"), QStringLiteral("navigation"), QStringLiteral("mode")},
                       navModeBox_->currentData().toString());
    });
    remoteForm->addRow(tr("Paging:"), navModeBox_);
    navAxisBox_ = new QComboBox(this);
    navAxisBox_->setObjectName("zoneNavAxis");
    navAxisBox_->addItem(tr("Up-down"), QStringLiteral("vertical"));
    navAxisBox_->addItem(tr("Left-right"), QStringLiteral("horizontal"));
    navAxisBox_->setToolTip(tr("Direction of paging or scrolling: up-down or left-right."));
    connect(navAxisBox_, qOverload<int>(&QComboBox::activated), this, [this] {
        setRemoteField({QStringLiteral("display"), QStringLiteral("navigation"), QStringLiteral("axis")},
                       navAxisBox_->currentData().toString());
    });
    remoteForm->addRow(tr("Paging direction:"), navAxisBox_);
    // Один шрифт на весь текст пульта (решение владельца 29.11): заголовок, часы, страницы,
    // подписи и плитки. Правка заменяет старые роли одним объектом `fonts`.
    fontSizeBox_ = new QSpinBox(this);
    fontSizeBox_->setObjectName("zoneFontSize");
    fontSizeBox_->setRange(0, harmony::app::remoteSchema::kTextSizeMax);
    fontSizeBox_->setSpecialValueText(tr("auto"));
    fontSizeBox_->setSuffix(QStringLiteral(" px"));
    fontSizeBox_->setToolTip(tr("One text size for the whole remote. Empty (auto): the size is fitted to each cell."));
    connect(fontSizeBox_, &QSpinBox::editingFinished, this, [this] {
        QJsonObject font;
        if (fontSizeBox_->value() > 0) font.insert(QStringLiteral("size"), fontSizeBox_->value());
        font.insert(QStringLiteral("weight"), fontBoldCheck_->isChecked() ? QStringLiteral("bold")
                                                                         : QStringLiteral("normal"));
        setRemoteField({QStringLiteral("fonts")}, font);
    });
    remoteForm->addRow(tr("Text size:"), fontSizeBox_);
    fontBoldCheck_ = new QCheckBox(tr("Bold text"), this);
    fontBoldCheck_->setObjectName("zoneFontBold");
    fontBoldCheck_->setToolTip(tr("Makes every text on the remote bold: button names, screen labels, title and "
                                  "clock. This is the thickness of the one shared font, not of a single button."));
    connect(fontBoldCheck_, &QCheckBox::toggled, this, [this](bool bold) {
        QJsonObject font;
        if (fontSizeBox_->value() > 0) font.insert(QStringLiteral("size"), fontSizeBox_->value());
        font.insert(QStringLiteral("weight"), bold ? QStringLiteral("bold") : QStringLiteral("normal"));
        setRemoteField({QStringLiteral("fonts")}, font);
    });
    remoteForm->addRow(fontBoldCheck_);

    // «Плитки» пульта (UI7): ключи `tiles` — оформление плиток всех экранов без своих.
    // Каскад его уже читает, включая `tiles.image` и `imageFit`. Перенесены на вкладку
    // «Экраны» (владелец 08.12.2026: плитки — настройка экрана, а не параметры пульта);
    // заголовок уточнён, чтобы не сливаться с «Плитками» открытого экрана.
    auto* remoteTilesGroup = new AccordionGroup(tr("Tiles of all screens"), this);
    remoteTilesGroup->setObjectName("zoneRemoteTilesGroup");
    remoteTilesGroup->setCard(allScreensScope, true);
    remoteTilesGroup_ = remoteTilesGroup;
    QFormLayout* const remoteTilesForm = remoteTilesGroup->form();
    addTileStyleRows(remoteTilesForm, QStringLiteral("remoteTile"), TileLevel::Remote, remoteTileFields_);
    addContentRows(remoteTilesForm, QStringLiteral("remoteTile"), TileLevel::Remote);
    pageLayout(3)->addWidget(remoteTilesGroup);
    tilesHint_ = new QLabel(this);
    tilesHint_->setObjectName("pageMeta");
    tilesHint_->setWordWrap(true);
    pageLayout(3)->addWidget(tilesHint_);

    // UI6: общие шапка и подвал всего пульта — `display.regions.header|footer`. Правка
    // отменяется (RegionCommand); высота 0 и меньше убирает регион целиком.
    const auto remoteBandHeight = [this](const QString& name, const QString& band) {
        auto* box = new QDoubleSpinBox(this);
        box->setObjectName(name);
        box->setDecimals(1);
        box->setRange(0, 400);
        box->setSpecialValueText(tr("none"));
        box->setToolTip(tr("Height in screen units. The zone stays in place when tiles scroll."));
        connect(box, &QDoubleSpinBox::editingFinished, this, [this, box, band] {
            setRemoteBandField(band, {QStringLiteral("height")}, zoneEditing::round2(box->value()),
                               band == QLatin1String("header") ? tr("Change header") : tr("Change footer"));
        });
        return box;
    };
    const auto remoteBandColour = [this](QLineEdit*& input, const QString& band) {
        return [this, &input, band] {
            if (const auto value = colourValue(input))
                setRemoteBandField(band, {QStringLiteral("color")}, *value,
                                   band == QLatin1String("header") ? tr("Change header") : tr("Change footer"));
        };
    };
    const auto remoteBandImage = [this](QLineEdit*& input, const QString& band) {
        return [this, &input, band] {
            if (const auto value = imageValue(input))
                setRemoteBandField(band, {QStringLiteral("image")}, *value,
                                   band == QLatin1String("header") ? tr("Change header") : tr("Change footer"));
        };
    };
    // Шапка и подвал — экранные настройки (владелец 08.12.2026): перенесены с вкладки
    // «Параметры» на «Экраны», над свободным местом внизу вкладки.
    // Общая карточка стоит сразу под «своей» карточкой того же региона на странице «Вид»
    // и видна, пока у экрана своей шапки/подвала нет (refreshScopeGroups()).
    const auto addRemoteBandGroup = [this, &pageLayout](QWidget* anchor, const QString& title, const char* name) {
        auto* box = new AccordionGroup(title, this);
        box->setObjectName(QLatin1String(name));
        box->setCard(tr("All screens"), true);
        QVBoxLayout* page = pageLayout(1);
        page->insertWidget(page->indexOf(anchor) + 1, box);
        return std::pair{box, box->form()};
    };
    const auto [remoteHeaderGroup, remoteHeaderForm] = addRemoteBandGroup(headerGroup, tr("Header"), "zoneRemoteHeaderGroup");
    remoteHeaderGroup_ = remoteHeaderGroup;
    remoteHeaderHeightBox_ = remoteBandHeight("zoneRemoteHeaderHeight", QStringLiteral("header"));
    remoteHeaderForm->addRow(tr("Height:"), remoteHeaderHeightBox_);
    const auto [remoteHeaderColourRow, remoteHeaderColourPick] =
        colourRow(remoteHeaderColorEdit_, "zoneRemoteHeaderColor", nullptr,
                  remoteBandColour(remoteHeaderColorEdit_, QStringLiteral("header")), [](const QString&) {});
    remoteHeaderColorEdit_->setPlaceholderText(tr("transparent"));
    remoteHeaderForm->addRow(tr("Colour:"), remoteHeaderColourRow);
    const auto [remoteHeaderImageRow, remoteHeaderImageBrowse] =
        imageRow(remoteHeaderImageEdit_, "zoneRemoteHeaderImage",
                 remoteBandImage(remoteHeaderImageEdit_, QStringLiteral("header")));
    remoteHeaderForm->addRow(tr("Picture:"), remoteHeaderImageRow);
    remoteHeaderPinnedCheck_ = new QCheckBox(tr("Pinned"), this);
    remoteHeaderPinnedCheck_->setObjectName("zoneRemoteHeaderPinned");
    remoteHeaderPinnedCheck_->setToolTip(tr("The `pinned` flag of the regions schema (SCHEMA.md); the renderer does not use it yet."));
    connect(remoteHeaderPinnedCheck_, &QCheckBox::toggled, this, [this](bool on) {
        setRemoteBandField(QStringLiteral("header"), {QStringLiteral("pinned")}, on, tr("Change header"));
    });
    remoteHeaderForm->addRow(remoteHeaderPinnedCheck_);
    Q_UNUSED(remoteHeaderColourPick)
    Q_UNUSED(remoteHeaderImageBrowse)

    const auto [remoteFooterGroup, remoteFooterForm] = addRemoteBandGroup(footerGroup, tr("Footer"), "zoneRemoteFooterGroup");
    remoteFooterGroup_ = remoteFooterGroup;
    remoteFooterHeightBox_ = remoteBandHeight("zoneRemoteFooterHeight", QStringLiteral("footer"));
    remoteFooterForm->addRow(tr("Height:"), remoteFooterHeightBox_);
    const auto [remoteFooterColourRow, remoteFooterColourPick] =
        colourRow(remoteFooterColorEdit_, "zoneRemoteFooterColor", nullptr,
                  remoteBandColour(remoteFooterColorEdit_, QStringLiteral("footer")), [](const QString&) {});
    remoteFooterColorEdit_->setPlaceholderText(tr("transparent"));
    remoteFooterForm->addRow(tr("Colour:"), remoteFooterColourRow);
    const auto [remoteFooterImageRow, remoteFooterImageBrowse] =
        imageRow(remoteFooterImageEdit_, "zoneRemoteFooterImage",
                 remoteBandImage(remoteFooterImageEdit_, QStringLiteral("footer")));
    remoteFooterForm->addRow(tr("Picture:"), remoteFooterImageRow);
    Q_UNUSED(remoteFooterColourPick)
    Q_UNUSED(remoteFooterImageBrowse)

    // V4.1: «Создать по образцу…» копирует папку модели, у которой файл есть. Файл самой
    // модели создаёт первое сохранение (решение владельца 02.12), поэтому действия «создать
    // заготовку» в редакторе нет.
    auto* profileGroup = new AccordionGroup(tr("Profile file"), this);
    // Скрывать не нужно (владелец 08.12.2026: «место позволяет»): карточка всегда раскрыта.
    profileGroup->setCard();
    QFormLayout* const profileForm = profileGroup->form();
    sampleBox_ = new QComboBox(this);
    sampleBox_->setObjectName("zoneSampleSource");
    sampleBox_->setToolTip(tr("Model whose folder is copied. A model without a profile cannot be a sample."));
    for (const QString& id : models)
        if (harmony::profileFor(id.toStdString()).loaded) sampleBox_->addItem(modelName(id), id);
    profileForm->addRow(tr("Sample:"), sampleBox_);
    createFromSampleButton_ = new QPushButton(tr("Create from sample…"), this);
    createFromSampleButton_->setObjectName("zoneCreateFromSample");
    createFromSampleButton_->setToolTip(tr("Copy the folder of the model above and replace its id. An existing profile is not overwritten."));
    connect(createFromSampleButton_, &QPushButton::clicked, this, &ZoneEditorDialog::createProfileFromSample);
    auto* profileButtons = new QHBoxLayout;
    profileButtons->setContentsMargins(0, 0, 0, 0);
    profileButtons->setSpacing(6);
    profileButtons->addWidget(createFromSampleButton_);
    profileButtons->addStretch(1);
    profileForm->addRow(profileButtons);
    // Описание кнопки на вкладке (владелец 08.12.2026): назначение и условие работы видны
    // без наведения курсора.
    auto* profileHint = new QLabel(this);
    profileHint->setObjectName("pageMeta");
    profileHint->setWordWrap(true);
    profileHint->setText(tr("Creates this model's profile file by copying the folder of the sample selected above. "
                            "Only needed while the model has no profile of its own: an existing profile is never overwritten."));
    profileForm->addRow(profileHint);
    remoteLayout->addWidget(profileGroup);
    refreshProfileActions();

    remoteLayout->addStretch(1);

    // Вкладка «Проверка» (решение владельца 08.12.2026): поднята на уровень верхних
    // вкладок, поэтому подвкладки «Зоны»/«Настройка» не нужны («можно и слово зоны убрать»).
    // На странице два списка: корпус и открытый экран; клик по строке выделяет зону на холсте.
    auto* checkPage = new QWidget(this);
    auto* checkLayout = new QVBoxLayout(checkPage);
    checkLayout->setContentsMargins(0, 12, 0, 0);
    checkLayout->setSpacing(6);
    // Каждый список — своя карточка: название, итоговая строка («замечаний нет») и список.
    const auto addCheckSection = [this, checkLayout](const QString& title, QLabel** label, QListWidget** list) {
        auto* card = new AccordionGroup(title, this);
        card->setCard();
        checkLayout->addWidget(card);
        *label = new QLabel(this);
        (*label)->setWordWrap(true);
        card->form()->addRow(*label);
        *list = new QListWidget(this);
        (*list)->setMinimumHeight(120);
        card->form()->addRow(*list);
        connect(*list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
            const int zone = item->data(Qt::UserRole).toInt();
            if (zone >= 0) { canvas_->setSelection({zone}); canvas_->reveal(zone); }
        });
    };
    addCheckSection(tr("Body"), &checkLabel_, &checkList_);
    addCheckSection(tr("Screens"), &screenCheckLabel_, &screenCheckList_);
    checkLayout->addStretch(1);
    // Позиция 2: «Проверка» между «Экранами» и «Параметрами».
    addTabPage(checkPage, tr("Check"), 2);

    // ── Низ: одна строка состояния и кнопки ──
    // Обе подписи в одной строке и без переноса: высота низа не прыгает при длинном тексте.
    statusLabel_ = new ElidedLabel(this);

    noteLabel_ = new ElidedLabel(this);
    noteLabel_->setObjectName("pageMeta");
    noteLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    auto* statusRow = new QHBoxLayout;
    statusRow->setContentsMargins(0, 0, 0, 0);
    statusRow->setSpacing(12);
    statusRow->addWidget(statusLabel_, 2);
    statusRow->addWidget(noteLabel_, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    saveButton_ = buttons->addButton(tr("Save changes"), QDialogButtonBox::AcceptRole);
    saveButton_->setObjectName("zoneSave");
    saveButton_->setAutoDefault(false);
    saveButton_->setIcon(icons::make(icons::Icon::Save));
    auto* saveShortcut = new QAction(this);
    saveShortcut->setShortcut(QKeySequence::Save);
    addAction(saveShortcut);
    connect(saveShortcut, &QAction::triggered, this, [this] { if (auto* focus = focusWidget()) focus->clearFocus(); save(); });
    connect(saveButton_, &QPushButton::clicked, this, &ZoneEditorDialog::save);
    connect(buttons, &QDialogButtonBox::rejected, this, &ZoneEditorDialog::reject);

    // ── Сборка ──
    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(6);
    splitter->addWidget(canvas_);
    // Без прокрутки: панель занимает всю высоту окна, лишнее место остаётся пустым внутри вкладки.
    splitter->addWidget(rightPanel);
    // Правая панель шире холста: параметры служебных надписей (подпись + четыре поля +
    // размер) должны влезать без переносов (владелец 08.12.2026).
    splitter->setStretchFactor(0, 1);
    splitter->setStretchFactor(1, 1);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(12, 8, 12, 12);
    mainLayout->setSpacing(8);
    mainLayout->addWidget(toolbar);
    mainLayout->addWidget(splitter, 1);
    mainLayout->addLayout(statusRow);
    mainLayout->addWidget(buttons);

    // Списки не растягивают панель под длинный текст (ширину задаёт разделитель),
    // но и не схлопываются: Expanding + минимум в 10 символов.
    for (auto* box : {modelBox_, layerBox_, kindBox_, actionBox_, commandBox_, targetBox_, buttonBox_, roleBox_,
                      panelRoleBox_, driverBox_}) {
        box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        box->setMinimumContentsLength(10);
        box->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    const auto refreshUndo = [this, undoAction, redoAction] {
        undoAction->setText(tr("Undo"));
        redoAction->setText(tr("Redo"));
        undoAction->setToolTip(undo_.undoText());
        redoAction->setToolTip(undo_.redoText());
    };
    connect(&undo_, &QUndoStack::undoTextChanged, this, refreshUndo);
    connect(&undo_, &QUndoStack::redoTextChanged, this, refreshUndo);
    // Узкие окна: подписи форм переносятся над полями, а не распирают панель.
    for (auto* form : rightPanel->findChildren<QFormLayout*>()) form->setRowWrapPolicy(QFormLayout::WrapLongRows);
    // Правая панель не уже своего содержимого: ничего не обрезается по ширине.
    rightPanel->setMinimumWidth(std::max(380, rightPanel->minimumSizeHint().width()));
    splitter->setSizes({660, 600});
    // Загрузить модель
    const QString initialModel = models.contains(model) ? model : (models.isEmpty() ? QString() : models.first());
    if (!initialModel.isEmpty()) {
        const int idx = modelBox_->findData(initialModel);
        if (idx >= 0) modelBox_->setCurrentIndex(idx);
        loadModel(initialModel);
    }
}

void ZoneEditorDialog::applyState(const QString& layerKey, const State& state) {
    // Найти слой по ключу
    int index = -1;
    for (int i = 0; i < layers_.size(); ++i) {
        if (layers_[i].key == layerKey) {
            index = i;
            break;
        }
    }
    if (index < 0) return;

    // Применить состояние
    layers_[index].current = state;

    // Если это текущий слой — обновить интерфейс
    if (index == current_) {
        updateScreenBackdrop(); // экран на холсте отражает правки зон
        refreshAll();
    }
}

ZoneEditorDialog::~ZoneEditorDialog() {
    stopAutoZones();
}

void ZoneEditorDialog::reject() {
    if (!confirmDiscard()) return;
    stopAutoZones(); // окно закрывается: результат распознавания уже некуда добавить
    QDialog::reject();
}

// ── Загрузка модели ───────────────────────────────────────────────────────────

QByteArray ZoneEditorDialog::readResource(const QString& relative) {
    QFile file(remoteResources::folder() + QLatin1Char('/') + relative);
    if (file.open(QIODevice::ReadOnly)) return file.readAll();
    return remoteResources::data(QStringLiteral(":/res/") + relative);
}

QString ZoneEditorDialog::remotePath() const {
    return QStringLiteral("remotes/") + model_ + QLatin1Char('/') + remoteResources::kProfileFile;
}

bool ZoneEditorDialog::adoptProfileFile() {
    const QString path = remotePath();
    const QString source = profileSource_.isEmpty() ? path : profileSource_;
    if (source == path) return true;
    if (const QString error = remoteResources::adoptLegacyProfile(model_); !error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    // Дальше сверка и запись идут по profile.json: старый файл уже в .bak.
    const auto it = files_.constFind(source);
    const QByteArray original = it == files_.cend() ? QByteArray() : *it;
    files_.remove(source);
    files_.insert(path, original);
    profileSource_ = path;
    return true;
}

bool ZoneEditorDialog::loadModel(const QString& model, bool keepHistory) {
    // V4.1: редактор не создаёт файлы сам — оформление создаёт действие вкладки «Пульт».
    // Один разбор файла: описание и текст зон берутся из того же текста, что сверяется при записи.
    const remoteResources::RemoteFile file = remoteResources::readRemote(model);
    const QJsonObject& remote = file.remote;
    const QByteArray& remoteText = file.current;
    const auto hardware = remote.value(QStringLiteral("hardware")).toObject();
    const auto zonesValue = hardware.value(QStringLiteral("zones"));
    QPixmap photo;
    photo.loadFromData(readResource(QStringLiteral("remotes/") + model + QStringLiteral("/") + remoteResources::kPhotoFile));

    // Модели без профиля: показываем фото пустым, файл создаёт действие.
    if (file.text.isEmpty() && remoteResources::data(file.path).isEmpty() && !photo.isNull()) {
        Layer body;
        body.key = QStringLiteral("body");
        body.caption = tr("Body");
        body.ref = QSizeF(photo.size());
        body.current = body.original;
        model_ = model;
        remote_ = QJsonObject();
        baseRemote_ = QJsonObject();
        pending_.clear();
        liveScreen_.reset();
        liveTiles_.reset();
        modelName_ = model;
        photo_ = photo;
        photoSize_ = QSizeF(photo.size());
        modes_.clear();
        layers_ = {body};
        current_ = -1;
        files_.clear();
        profileSource_ = file.path;
        files_.insert(profileSource_, QByteArray());
        if (!keepHistory) undo_.clear();
        canvas_->setBackdrop(photo_, photoSize_);
        note(tr("Photo without zones; the profile file is created on the first save."));
        previousScreen_.reset();
        showLayer(0);
        return true;
    }

    if (remote.isEmpty() || !zonesValue.isArray() || photo.isNull()) {
        QString text = tr("Could not read the resources of remote %1.").arg(model);
        if (!file.error.isEmpty()) text += QStringLiteral("\n\n") + file.error;
        else if (const QString problem = remoteResources::modelError(model); !problem.isEmpty()) text += QStringLiteral("\n\n") + problem;
        QMessageBox::warning(this, windowTitle(), text);
        return false;
    }

    QList<Layer> layers;
    Layer body;
    body.key = QStringLiteral("body");
    body.caption = tr("Body");
    body.ref = QSizeF(photo.size());
    body.original.zones = zonesValue.toArray();
    const QRectF screen = zoneEditing::rectOf(
        QJsonObject{{QStringLiteral("rect"), remote.value(QStringLiteral("display")).toObject().value(QStringLiteral("rect"))}});
    if (screen.isValid()) body.original.screen = screen;
    body.originalText = zoneEditing::zoneTexts(remoteText).value_or(QList<QByteArray>());
    if (body.originalText.size() != body.original.zones.size()) body.originalText.clear();
    body.current = body.original;
    layers.append(body);

    // Экраны модели: у каждого свои ячейки `cells` в единицах `ref`.
    QSet<QString> modeNames;
    for (const auto& value : remote.value(QStringLiteral("screens")).toArray()) {
        const auto screenObject = value.toObject();
        const QString id = screenObject.value(QStringLiteral("id")).toString();
        const auto ref = screenObject.value(QStringLiteral("ref")).toArray();
        if (id.isEmpty() || ref.size() != 2) continue;
        modeNames.insert(id);
        Layer l;
        l.key = id;
        l.layout = id;
        l.modes = {id};
        l.caption = tr("Screen: %1").arg(RemoteView::screenModeName(id));
        l.role = screenObject.value(QStringLiteral("role")).toString();
        l.screen = screenObject;
        l.screen.remove(QStringLiteral("cells"));
        l.ref = QSizeF(ref[0].toDouble(), ref[1].toDouble());
        l.original.zones = screenObject.value(QStringLiteral("cells")).toArray();
        const QJsonObject gridObject = screenObject.value(QStringLiteral("grid")).toObject();
        l.original.gap = gridObject.value(QStringLiteral("gap")).toDouble(zoneEditing::kDefaultGap);
        // Зона плиток: из grid.area, а без неё — по самим плиткам (в файл тогда пишется, только если её изменить).
        const QRectF area = zoneEditing::rectOf(QJsonObject{{QStringLiteral("rect"), gridObject.value(QStringLiteral("area"))}});
        l.original.ownArea = area.isValid();
        l.original.screen = area.isValid() ? std::optional<QRectF>(area) : tilesBounds(l.original.zones, l.original.gap);
        l.originalText = zoneEditing::zoneTexts(remoteText, id).value_or(QList<QByteArray>());
        if (l.originalText.size() != l.original.zones.size()) l.originalText.clear();
        l.current = l.original;
        layers.append(l);
    }

    // Общая зона плиток: tiles.area, а без неё — самая частая зона экранов без своей (у 1000/1100 — экранов
    // активностей); экраны с другой зоной (команды с боковыми панелями) считаются экранами со своей зоной.
    const QRectF tilesArea = zoneEditing::rectOf(
        QJsonObject{{QStringLiteral("rect"), remote.value(QStringLiteral("tiles")).toObject().value(QStringLiteral("area"))}});
    std::optional<QRectF> common = tilesArea.isValid() ? std::optional<QRectF>(tilesArea) : std::nullopt;
    if (!common) {
        QList<QRectF> seen;
        QList<int> counts;
        for (const Layer& l : layers) {
            if (l.body() || l.original.ownArea || !l.original.screen) continue;
            const qsizetype at = seen.indexOf(*l.original.screen);
            if (at < 0) {
                seen.append(*l.original.screen);
                counts.append(1);
            } else {
                ++counts[at];
            }
        }
        for (qsizetype i = 0; i < seen.size(); ++i)
            if (!common || counts[i] > counts[seen.indexOf(*common)]) common = seen[i];
    }
    for (Layer& l : layers) {
        if (l.body() || l.original.ownArea || !l.original.screen || !common) continue;
        if (tilesArea.isValid()) l.original.screen = common; // зона из файла
        else if (*l.original.screen != *common) l.original.ownArea = true;
        l.current = l.original;
    }
    // Зона плиток не больше остатка между шапкой и подвалом: заходящая под них обрезается.
    for (Layer& l : layers) {
        if (l.body() || !l.original.screen) continue;
        const auto zones = remoteResources::screenZones(l.screen);
        if (!zones.any) continue;
        const QRectF inside = l.original.screen->intersected(zones.body);
        if (inside.isValid() && !inside.isEmpty()) l.original.screen = inside;
        else l.original.screen = zones.body;
        l.current = l.original;
    }

    // K5: подсказка `id` зоны — словарь вида `Key` в порядке словаря (вид зоны по имени
    // станет подсказкой в zoneEditor:E1).
    auto* completer = new QCompleter(dictionaryIdsForKind(harmony::PhysicalKind::Key), idEdit_);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    if (auto* old = idEdit_->completer()) old->deleteLater();
    idEdit_->setCompleter(completer);
    if (model != model_) stopAutoZones(); // распознавалось фото прежней модели
    model_ = model;
    remote_ = remote;
    // Файл прочитан заново: отложенные правки полей в него уже записаны (сохранение или
    // структурная правка), сверять их больше не с чем.
    baseRemote_ = remote;
    pending_.clear();
    liveScreen_.reset();
    liveTiles_.reset();
    modelName_ = remote.value(QStringLiteral("name")).toString().trimmed();
    if (modelName_.isEmpty()) modelName_ = model;
    photo_ = photo;
    photoSize_ = QSizeF(photo.size());
    modes_ = modeNames;
    layers_ = layers;
    current_ = -1;
    files_.clear();
    // Сверяется с диском при записи: исходный текст, а не переведённый. Путь — тот файл,
    // который прочитан сейчас: profile.json, а пока его нет — старый remote.json (V0).
    profileSource_ = file.sourcePath.isEmpty() ? file.path : file.sourcePath;
    files_.insert(profileSource_, file.text);
    // Историю правок очищает перечитывание, кроме записей регионов (UI6 п. 5): их команда
    // выполняется во время самой записи и была бы уничтожена вместе со стеком.
    if (!keepHistory) undo_.clear();
    canvas_->setBackdrop(photo_, photoSize_);

    layerBox_->blockSignals(true);
    layerBox_->clear();
    for (const Layer& l : layers_) layerBox_->addItem(l.caption);
    layerBox_->blockSignals(false);
    previousScreen_.reset();
    showLayer(0);
    return true;
}

// ── Вспомогательное ───────────────────────────────────────────────────────────

QJsonObject ZoneEditorDialog::zoneAt(int item) const {
    if (!hasLayer() || item < 0 || item >= layer().current.zones.size()) return {};
    return layer().current.zones[item].toObject();
}

QString ZoneEditorDialog::uniqueId(const QString& base, const QSet<QString>& taken) const {
    if (!taken.contains(base)) return base;
    for (int n = 2;; ++n) {
        const QString candidate = base + QString::number(n);
        if (!taken.contains(candidate)) return candidate;
    }
}

QSet<QString> ZoneEditorDialog::idsOf(const QJsonArray& zones) const {
    QSet<QString> ids;
    for (const auto& zone : zones) ids.insert(zone.toObject().value(QStringLiteral("id")).toString());
    return ids;
}

QList<zoneEditing::Issue> ZoneEditorDialog::issuesOf(const Layer& l) const {
    if (l.body()) return zoneEditing::checkBody(l.current.zones, photoSize_, l.current.screen);
    const QSet<QString> bodyIds = layers_.isEmpty() ? QSet<QString>() : idsOf(layers_.first().current.zones);
    // Шапка и подвал — по каскаду регионов открытого экрана (владелец 08.12.2026):
    // остаток между полосами — максимум для плиток, заход плитки на полосу — предупреждение.
    const auto regions = harmony::app::remoteSchema::screenRegions(l.screen, remote_);
    return zoneEditing::checkScreen(l.current.zones, l.ref, bodyIds, modes_, regions.header, regions.footer);
}

QList<QByteArray> ZoneEditorDialog::linesOf(const Layer& l) {
    // Неизменённая зона переносится исходным текстом; остальные записываются заново.
    QList<QByteArray> lines;
    QList<bool> used(l.original.zones.size(), false);
    for (const auto& value : l.current.zones) {
        const auto zone = value.toObject();
        int match = -1;
        if (!l.originalText.isEmpty()) {
            for (int i = 0; i < l.original.zones.size(); ++i) {
                if (!used[i] && l.original.zones[i].toObject() == zone) {
                    match = i;
                    break;
                }
            }
        }
        if (match >= 0) {
            used[match] = true;
            lines.append(l.originalText[match]);
        } else {
            lines.append(zoneEditing::zoneLine(zone));
        }
    }
    return lines;
}

bool ZoneEditorDialog::isDirty() const {
    // Отложенные правки полей («Пульт»/«Экраны») — тоже несохранённые изменения:
    // кнопка «Сохранить изменения» и вопрос при откате учитывают и их.
    if (!pending_.isEmpty()) return true;
    for (const Layer& l : layers_)
        if (!l.draft && !(l.current == l.original)) return true;
    return false;
}

// ── Показ слоя и обновление виджетов ──────────────────────────────────────────

void ZoneEditorDialog::showLayer(int index, bool keepView) {
    if (index < 0 || index >= layers_.size()) return;
    liveScreen_.reset(); // недописанный цвет относится к прежнему экрану
    current_ = index;
    layerBox_->blockSignals(true);
    layerBox_->setCurrentIndex(index);
    layerBox_->blockSignals(false);
    const Layer& l = layer();
    if (l.body()) {
        // Корпус: фото пульта, зоны в его пикселях.
        canvas_->setBackdrop(photo_, photoSize_);
        canvas_->setSelection({});
        canvas_->setLayer(QRectF(QPointF(0, 0), photoSize_), l.ref, false, keepView);
    } else {
        // Экран: на месте фото — реальный вид экрана, зоны рисуются поверх и правятся прямо на нём.
        const QSizeF size = l.ref.isValid() ? l.ref : QSizeF(320, 240);
        updateScreenBackdrop();
        canvas_->setSelection({});
        canvas_->setLayer(QRectF(QPointF(0, 0), size), l.ref, false, keepView);
    }
    refreshAll();
    canvas_->setFocus();
}

void ZoneEditorDialog::updateScreenBackdrop() {
    if (!hasLayer() || layer().body()) return;
    const Layer& l = layer();
    const QSizeF size = l.ref.isValid() ? l.ref : QSizeF(320, 240);
    // Настоящая отрисовка экрана тем же рендерером, что и в программе: фон, панели, оформление ячеек.
    // Картинка вдвое больше единиц слоя, чтобы при увеличении не была мутной.
    RemoteView preview;
    preview.setRemoteProfile(model_);
    preview.resize(photoSize_.toSize());
    QList<RemoteView::ActivityItem> activities;
    QList<RemoteView::ActivityItem> devices;
    QStringList commands;
    for (int i = 1; i <= 12; ++i) {
        activities.append({tr("Activity %1").arg(i), "VirtualTelevisionN", false});
        commands.append(tr("Command %1").arg(i));
        // Тип устройства нужен экрану устройств: значок берётся из набора устройств, и
        // предпросмотр показывает плитки так же, как настоящий экран (имена синтетические).
        devices.append({tr("Device %1").arg(i), "Television", false});
    }
    preview.setActivities(activities);
    preview.setDevices(devices);
    preview.setSoftButtons(tr("Commands"), commands);
    // Несохранённые правки полей («Пульт»/«Экраны») видны сразу: снимок ресурсов ещё старый,
    // поэтому рендеру передаётся черновик — remote_ с экраном открытого слоя. Правки зон
    // и черновик экрана обрабатывает overrideScreen() ниже (он вызывается позже и важнее).
    const bool pendingHere = std::any_of(pending_.cbegin(), pending_.cend(),
                                         [this](const PendingEdit& edit) {
                                             return edit.screenId.isEmpty() || edit.screenId == layer().layout;
                                         });
    if (pendingHere) {
        QJsonObject draft = remote_;
        QJsonArray screens = draft.value(QStringLiteral("screens")).toArray();
        for (int i = 0; i < screens.size(); ++i) {
            if (screens[i].toObject().value(QStringLiteral("id")).toString() != layer().layout) continue;
            QJsonObject screen = liveScreen_.value_or(layer().screen);
            screen.insert(QStringLiteral("id"), layer().layout);
            screen.insert(QStringLiteral("ref"), QJsonArray{l.ref.width(), l.ref.height()});
            screen.insert(QStringLiteral("cells"), l.current.zones);
            screens[i] = screen;
        }
        draft.insert(QStringLiteral("screens"), screens);
        preview.overrideProfile(draft);
    }
    // Несохранённые правки зон сразу видны на экране; черновик рисуется целиком из своего объекта экрана.
    if (l.draft || liveScreen_ || !(l.current.zones == l.original.zones)) {
        QJsonObject screen = liveScreen_.value_or(l.screen);
        screen.insert(QStringLiteral("id"), l.layout);
        screen.insert(QStringLiteral("ref"), QJsonArray{l.ref.width(), l.ref.height()});
        screen.insert(QStringLiteral("cells"), l.current.zones);
        // Заголовок в шапке нужен только черновику экрана в редакторе, в profile.json его нет.
        if (l.draft) screen.insert(QStringLiteral("title"), roleTitle(l.role));
        preview.overrideScreen(screen);
    }
    if (liveTiles_) preview.overrideTiles(*liveTiles_);
    if (!l.modes.isEmpty()) preview.selectScreenMode(l.modes.first());
    QPixmap screen = preview.screenPreview((size * 2).toSize().expandedTo(QSize(2, 2)));
    if (screen.isNull()) {
        // У пульта нет области экрана: рисовать нечем, остаётся однотонный фон.
        QColor background(l.screen.value(QStringLiteral("background")).toObject().value(QStringLiteral("color")).toString());
        if (!background.isValid()) background = QColor(QString::fromLatin1(kDefaultBackground));
        screen = QPixmap(size.toSize().expandedTo(QSize(1, 1)));
        screen.fill(background);
    }
    canvas_->setBackdrop(screen, size);
    canvas_->setTileRadius(remoteSchema::resolveCellStyle({}, l.screen, remote_).radius);
}

void ZoneEditorDialog::refreshAll() {
    if (!hasLayer()) return;
    const Layer& l = layer();
    // Рамка на корпусе — область экрана на фото, на экране — зона плиток.
    canvas_->setFrameCaption(l.body() ? QString() : l.current.ownArea ? tr("Tile area of this screen") : tr("Tile area of all screens"));
    canvas_->setZones(l.current.zones, l.current.screen);
    autoAction_->setEnabled(l.body() || autoProcess_); // идущее распознавание можно отменить с любого слоя
    screenCheck_->blockSignals(true);
    screenCheck_->setVisible(l.body());
    screenCheck_->setChecked(l.body() && l.current.screen.has_value());
    screenCheck_->blockSignals(false);
    refreshList();
    refreshScreens();
    refreshProperties();
    refreshContext();
    refreshCheck();
    refreshRemote();
    updateTitle();
    saveButton_->setEnabled(isDirty());
    const QString ctrl = labels::modifier(Qt::ControlModifier);
    const QString shift = labels::modifier(Qt::ShiftModifier);
    noteLabel_->setFullText(tr("Arrows move, %1+arrows resize, %2 ×10, %3 disables snapping, left button on empty space "
                               "pans (click clears selection), %2/%1+drag selects several zones, %1+wheel zooms.")
                                .arg(ctrl, shift, labels::modifier(Qt::AltModifier)));
}

void ZoneEditorDialog::updateTitle() {
    QString title = tr("Zone Editor — %1").arg(modelName_);
    if (isDirty()) title += QStringLiteral(" *");
    setWindowTitle(title);
}

void ZoneEditorDialog::note(const QString& text) {
    statusLabel_->setFullText(text);
}

// ── История правок и обработчики ──────────────────────────────────────────────

ZoneEditorDialog::State ZoneEditorDialog::followArea(const Layer& l, State next) const {
    // Зона плиток сдвинута или растянута (мышью, полями, выравниванием): плитки сразу ложатся в неё той же сеткой.
    const bool hasTiles = std::any_of(next.zones.begin(), next.zones.end(),
                                      [](const QJsonValue& value) { return isSlot(value.toObject()); });
    if (!l.body() && hasTiles && next.screen && next.screen->isValid() && next.screen != l.current.screen) {
        const QSize grid = slotGrid(next.zones);
        next = laidOut(next, grid.width(), grid.height(), next.gap, *next.screen);
    }
    return next;
}

void ZoneEditorDialog::edit(const QString& text, const State& after, const QString& mergeKey) {
    if (!hasLayer() || after == layer().current) return;
    const Layer& l = layer();
    const State next = followArea(l, after);
    // Общая зона плиток пульта сдвинута: та же зона и раскладка у всех экранов без своей зоны, одним шагом отмены.
    const bool common = !l.body() && !l.current.ownArea && !next.ownArea && next.screen && next.screen != l.current.screen;
    if (!common) {
        undo_.push(new StateCommand(this, l.key, l.current, next, text, mergeKey));
        return;
    }
    undo_.beginMacro(text);
    for (int i = 0; i < layers_.size(); ++i) {
        const Layer& other = layers_[i];
        if (i == current_ || other.body() || other.current.ownArea || !other.current.screen) continue;
        State shifted = other.current;
        shifted.screen = next.screen;
        undo_.push(new StateCommand(this, other.key, other.current, followArea(other, shifted), text));
    }
    undo_.push(new StateCommand(this, l.key, l.current, next, text)); // последним: открытый экран обновляет окно
    undo_.endMacro();
}

void ZoneEditorDialog::editLayers(const QString& text, const QList<LayerChange>& changes, const QString& mergeKey) {
    if (changes.isEmpty()) return; // пустой макрос не начинаем
    undo_.beginMacro(text);
    for (const LayerChange& change : changes)
        undo_.push(new StateCommand(this, change.key, change.before, change.after, text, mergeKey));
    undo_.endMacro();
}

void ZoneEditorDialog::onCanvasGeometry(const QString& text, const QString& mergeKey) {
    if (!hasLayer()) return;
    State after = layer().current;
    after.zones = canvas_->zones();
    after.screen = canvas_->screen();
    edit(text, after, mergeKey);
}

void ZoneEditorDialog::onListSelection() {
    QList<int> items;
    for (int row = 0; row < zoneList_->count(); ++row)
        if (zoneList_->item(row)->isSelected()) items.append(zoneList_->item(row)->data(Qt::UserRole).toInt());
    canvas_->setSelection(items);
    refreshProperties();
    refreshContext();
    if (!items.isEmpty()) canvas_->reveal(items.first());
}

void ZoneEditorDialog::onModelChosen(int index) {
    if (index < 0) return;
    const QString id = modelBox_->itemData(index).toString();
    if (id == model_) return;
    if (confirmDiscard() && loadModel(id)) return;
    QSignalBlocker block(modelBox_);
    modelBox_->setCurrentIndex(modelBox_->findData(model_));
}

} // namespace harmony::app
