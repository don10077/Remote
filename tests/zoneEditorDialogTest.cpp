#include "../app/src/widgets/zoneEditorDialog.h"
#include "../app/src/widgets/zoneEditorShared.h"
#include "../app/src/remoteResources.h"
#include "../app/src/zoneEditing.h"
#include "../app/src/i18n.h"
#include "profileNames.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDebug>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHash>
#include <QProcess>
#include <QPushButton>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QScopeGuard>
#include <QSpinBox>
#include <QTabWidget>
#include <QToolButton>
#include <QMouseEvent>
#include <QUndoStack>
#include <QTemporaryDir>
#include <QDir>
#include <QImage>
#include <utility>
#include <gtest/gtest.h>

namespace {
/// Разворачивает все группы-аккордеоны окна: по умолчанию они свёрнуты (решение владельца
/// 08.12.2026), а тесты правят поля внутри групп и проверяют их видимость.
void expandAccordionGroups(QWidget* dialog) {
    for (auto* group : dialog->findChildren<harmony::app::zoneEditorDetail::AccordionGroup*>())
        group->setExpanded(true);
}

/// Профиль модели в рабочей папке рядом с exe. Снимок обоих имён: после V0 каталог,
/// оставшийся от прошлой версии, может содержать только старое `remote.json`.
struct WorkingProfile {
    QString model;
    QString modern, legacy, backup;
    QByteArray modernBytes, legacyBytes;

    explicit WorkingProfile(const QString& id) : model(id) {
        const QString root = harmony::app::remoteResources::folder();
        using namespace harmony::testpaths;
        EXPECT_TRUE(startup(root).isEmpty()) << "папка ресурсов не подготовлена, как при запуске программы (S1)";
        modern = QDir(root).filePath(modelKey(model, harmony::app::remoteResources::kProfileFile));
        legacy = QDir(root).filePath(modelKey(model, harmony::app::remoteResources::kLegacyProfileFile));
        backup = QDir(root).filePath(modelKey(model, harmony::app::remoteResources::kLegacyProfileBackup));
        modernBytes = read(modern);
        legacyBytes = read(legacy);
    }
    static QByteArray read(const QString& path) {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    /// Встроенный профиль модели — исходное состояние для теста.
    QByteArray builtin() const {
        QFile file(harmony::testpaths::builtinProfile(model));
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
    /// Положить встроенный профиль под новым именем, убрав старое имя и `.bak`.
    /// Нужно потому, что рабочая папка живёт между прогонами: после падения в ней мог
    /// остаться испорченный или пустой `profile.json`, а prepareFolder() его не трогает.
    bool installBundled() const {
        const QByteArray bytes = builtin();
        if (bytes.isEmpty()) return false;
        // A clean checkout has no model folder beside the test executable yet.
        if (!QDir().mkpath(QFileInfo(modern).absolutePath())) return false;
        QFile::remove(legacy);
        QFile::remove(backup);
        QFile out(modern);
        if (!out.open(QIODevice::WriteOnly)) return false;
        const bool written = out.write(bytes) == bytes.size();
        out.close();
        return written;
    }
    /// Состояние до V0: тот же встроенный профиль, но только под старым именем.
    bool installLegacyOnly() const {
        return installBundled() && QFile::rename(modern, legacy);
    }
    /// Вернуть ровно то, что было до теста, и перечитать ресурсы. Пустой снимок
    /// (файла не было или он был нулевой длины) не восстанавливается: мусор не возвращаем.
    void restore() const {
        QFile::remove(modern);
        QFile::remove(legacy);
        QFile::remove(backup);
        for (const auto& [path, bytes] : {std::pair{modern, modernBytes}, std::pair{legacy, legacyBytes}}) {
            if (bytes.isEmpty()) continue;
            QFile out(path);
            if (out.open(QIODevice::WriteOnly)) out.write(bytes);
        }
        harmony::app::remoteResources::reload();
    }
};
}

TEST(ZoneEditorDialog, ActionFieldsUpdateJsonAndPreview) {
    // Диалог читает рабочую папку: её готовит запуск программы (S1), reload перечитывает её.
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    const auto preview = qEnvironmentVariable("HARMONY_ZONE_PREVIEW_DIR");
    if (!preview.isEmpty()) harmony::app::i18n::install(*qobject_cast<QApplication*>(qApp), "ru");
    harmony::app::ZoneEditorDialog dialog("1100");
    dialog.show();
    QApplication::processEvents();
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* action = dialog.findChild<QComboBox*>("zoneAction");
    ASSERT_NE(layer, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(action, nullptr);
    if (!preview.isEmpty()) {
        ASSERT_TRUE(QDir().mkpath(preview));
        ASSERT_TRUE(dialog.grab().save(preview + "/body.png"));
    }
    int selected = -1;
    for (int l = 1; l < layer->count() && selected < 0; ++l) {
        layer->setCurrentIndex(l);
        for (int i = 0; i < canvas->zones().size(); ++i) {
            const auto kind = canvas->zones()[i].toObject().value("kind").toString();
            if (kind == "ScreenKey" || kind == "ScreenSide") { selected = i; break; }
        }
    }
    ASSERT_GE(selected, 0);
    canvas->setSelection({selected});
    const auto before = canvas->zones()[selected].toObject();
    const int previous = action->findData("previous");
    ASSERT_GE(previous, 0);
    action->setCurrentIndex(previous);
    ASSERT_TRUE(QMetaObject::invokeMethod(action, "activated", Qt::DirectConnection, Q_ARG(int, previous)));
    const auto after = canvas->zones()[selected].toObject();
    EXPECT_EQ(after.value("page").toInt(), -1);
    EXPECT_FALSE(after.contains("key"));
    EXPECT_FALSE(after.contains("goto"));
    EXPECT_EQ(after.value("rect"), before.value("rect"));
    EXPECT_EQ(after.value("id"), before.value("id"));
    if (!preview.isEmpty()) {
        QApplication::processEvents();
        ASSERT_TRUE(dialog.grab().save(preview + "/screen.png"));
    }
    if (!preview.isEmpty()) harmony::app::i18n::install(*qobject_cast<QApplication*>(qApp), "en");
}

TEST(ZoneEditorDialog, ScreenToggleRestoresOriginalRectangle) {
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());   // запуск программы
    harmony::app::ZoneEditorDialog dialog("900");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* screen = dialog.findChild<QCheckBox*>("zoneScreenArea");
    ASSERT_NE(screen, nullptr);
    ASSERT_TRUE(canvas->screen());
    const auto before = canvas->screen();
    screen->setChecked(false);
    EXPECT_FALSE(canvas->screen());
    screen->setChecked(true);
    EXPECT_EQ(canvas->screen(), before);
}

TEST(ZoneEditorDialog, LeftButtonPansCanvasOnEmptySpace) {
    harmony::app::ZoneEditorDialog dialog("1100");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(canvas, nullptr);
    canvas->resize(800, 600);
    canvas->fitView();
    canvas->zoomTo(2.0); // вписанный слой виден целиком: сдвиг заметен только в увеличенном масштабе
    const auto send = [canvas](QEvent::Type type, const QPoint& pos, Qt::MouseButton button,
                               Qt::MouseButtons buttons) {
        QMouseEvent event(type, pos, pos, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas, &event);
    };
    // Пустое место: точка, под которой нет зоны.
    QPoint empty;
    for (int y = 0; y < canvas->height() && empty.isNull(); y += 4)
        for (int x = 0; x < canvas->width() && empty.isNull(); x += 4)
            if (canvas->itemAt(QPointF(x, y)) == harmony::app::ZoneCanvas::NO_ITEM) empty = {x, y};
    ASSERT_TRUE(!empty.isNull());
    const QRectF before = canvas->visibleLayerRect();

    // Щелчок без движения не двигает холст, но снимает выделение.
    canvas->setSelection({0});
    send(QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, empty, Qt::LeftButton, Qt::NoButton);
    EXPECT_EQ(canvas->visibleLayerRect(), before);
    EXPECT_TRUE(canvas->selection().isEmpty());

    // Перетаскивание левой кнопкой по пустому месту сдвигает холст вправо-вниз.
    send(QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, {empty.x() + 60, empty.y() + 40}, Qt::NoButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, {empty.x() + 60, empty.y() + 40}, Qt::LeftButton, Qt::NoButton);
    const QRectF after = canvas->visibleLayerRect();
    EXPECT_NE(after, before);
    EXPECT_LT(after.left(), before.left());
    EXPECT_LT(after.top(), before.top());
}

TEST(ZoneEditorDialog, Harmony900HasDifferentActivityAndCommandLayers) {
    harmony::app::ZoneEditorDialog dialog("900");
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(layer, nullptr);
    const auto preview = qEnvironmentVariable("HARMONY_ZONE_PREVIEW_DIR");
    QList<int> counts;
    for (int index = 1; index < layer->count(); ++index) {
        layer->setCurrentIndex(index);
        int slotCount = 0;
        for (const auto& zone : canvas->zones()) if (zone.toObject().value("kind") == "ScreenSlot") ++slotCount;
        counts.append(slotCount);
        if (!preview.isEmpty()) {
            dialog.show();
            QApplication::processEvents();
            EXPECT_TRUE(dialog.grab().save(preview + QString("/900-layer-%1.png").arg(index)));
        }
    }
    EXPECT_TRUE(counts.contains(3));
    EXPECT_TRUE(counts.contains(6));
}

TEST(ZoneEditorDialog, AutoZonesFlowVisibleOnCanvas) {
    // Как при запуске приложения: рабочая папка заполняется встроенными ресурсами.
    // Папка — та, что рядом с exe: авто-зоны берут фото оттуда (remoteResources::folder()).
    // Профиль 600 кладём заново из встроенного: папка живёт между прогонами и в ней мог
    // остаться испорченный файл, который prepareFolder() не перезаписывает.
    const WorkingProfile state("600");
    const auto restore = qScopeGuard([&] { state.restore(); });
    ASSERT_TRUE(state.installBundled());
    const auto error = harmony::app::remoteResources::reload();
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();
    harmony::app::ZoneEditorDialog dialog("600");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* action = dialog.findChild<QAction*>("autoZones");
    auto* selectAll = dialog.findChild<QAction*>("selectAll");
    auto* del = dialog.findChild<QAction*>("deleteZones");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(action, nullptr);
    dialog.show();
    QApplication::processEvents();
    ASSERT_GT(canvas->zones().size(), 0);
    if (selectAll) selectAll->trigger();
    if (del) del->trigger();
    QApplication::processEvents();
    EXPECT_EQ(canvas->zones().size(), 0);
    const QString idleText = action->text();
    action->trigger();
    // Распознавание асинхронное: пока оно идёт, на кнопке «Остановить»; ждём возврата подписи.
    EXPECT_NE(action->text(), idleText);
    QElapsedTimer timer;
    timer.start();
    while (action->text() != idleText && timer.elapsed() < 60000) QApplication::processEvents(QEventLoop::AllEvents, 50);
    ASSERT_EQ(action->text(), idleText) << "auto zones did not finish in 60 s";
    // Регрессия: каждая распознанная кнопка добавляется отдельной зоной.
    EXPECT_GE(canvas->zones().size(), 25);
    for (int i = 0; i < canvas->zones().size(); ++i)
        EXPECT_FALSE(canvas->zones()[i].toObject().value("id").toString().isEmpty());
    // Авто-зоны не пересекаются друг с другом (касание краями допустимо).
    for (int i = 0; i < canvas->zones().size(); ++i)
        for (int j = i + 1; j < canvas->zones().size(); ++j) {
            const QRectF a = harmony::app::zoneEditing::rectOf(canvas->zones()[i].toObject());
            const QRectF b = harmony::app::zoneEditing::rectOf(canvas->zones()[j].toObject());
            const QRectF common = a.intersected(b);
            EXPECT_TRUE(common.isEmpty() || common.width() * common.height() == 0) << i << " " << j;
        }
}

TEST(ZoneEditorDialog, AutoZonesCanBeStopped) {
    // Второе нажатие останавливает распознавание: процесс завершается, зоны не добавляются.
    const WorkingProfile state("600");
    const auto restore = qScopeGuard([&] { state.restore(); });
    ASSERT_TRUE(state.installBundled());
    const auto error = harmony::app::remoteResources::reload();
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();
    harmony::app::ZoneEditorDialog dialog("600");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* action = dialog.findChild<QAction*>("autoZones");
    auto* selectAll = dialog.findChild<QAction*>("selectAll");
    auto* del = dialog.findChild<QAction*>("deleteZones");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(action, nullptr);
    ASSERT_NE(selectAll, nullptr);
    ASSERT_NE(del, nullptr);
    dialog.show();
    QApplication::processEvents();
    selectAll->trigger();
    del->trigger();
    ASSERT_EQ(canvas->zones().size(), 0);
    const QString idleText = action->text();
    action->trigger();
    if (action->text() == idleText) GTEST_SKIP() << "Python is not available, nothing to stop";
    ASSERT_NE(dialog.findChild<QProcess*>("autoZonesProcess"), nullptr);
    action->trigger();
    EXPECT_EQ(action->text(), idleText);
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 1500) QApplication::processEvents(QEventLoop::AllEvents, 50);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    EXPECT_EQ(dialog.findChild<QProcess*>("autoZonesProcess"), nullptr);
    EXPECT_EQ(canvas->zones().size(), 0);
    EXPECT_TRUE(action->isEnabled());
}

TEST(ZoneEditorDialog, AutoZonesActionOnlyOnBodyLayer) {
    // Диалог читает рабочую папку: её готовит запуск программы (S1), reload перечитывает её.
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("1000");
    auto* action = dialog.findChild<QAction*>("autoZones");
    ASSERT_NE(action, nullptr);
    EXPECT_TRUE(action->isEnabled()); // слой корпуса
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    ASSERT_NE(layer, nullptr);
    ASSERT_GT(layer->count(), 1);
    layer->setCurrentIndex(1); // слой экрана
    EXPECT_FALSE(action->isEnabled());
    layer->setCurrentIndex(0);
    EXPECT_TRUE(action->isEnabled());
}

TEST(ZoneEditorDialog, RemoteFieldsWaitForSave) {
    // Редактор пишет в рабочую папку рядом с exe. Начинаем со встроенного профиля:
    // папка живёт между прогонами, и prepareFolder() не перезаписывает испорченный файл.
    const WorkingProfile state("600");
    const auto restore = qScopeGuard([&] { state.restore(); });
    ASSERT_TRUE(state.installBundled());
    const QByteArray original = state.builtin();
    ASSERT_FALSE(original.isEmpty());
    const auto error = harmony::app::remoteResources::reload();
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();

    harmony::app::ZoneEditorDialog dialog("600");
    auto* touch = dialog.findChild<QCheckBox*>("zoneTouch");
    auto* driver = dialog.findChild<QComboBox*>("zoneDriver");
    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(touch, nullptr);
    ASSERT_NE(driver, nullptr);
    ASSERT_NE(saveButton, nullptr);
    // W3: список формата убран (его никто не читает: формат определяется данными файла и
    // семейством каталога); список связи остался — без поля в файле показывает значение
    // каталога, с полем показывает значение файла и он приоритетнее.
    EXPECT_EQ(driver->currentData().toString(), "usb-hid");
    EXPECT_EQ(dialog.findChild<QComboBox*>("zoneFormat"), nullptr);
    EXPECT_FALSE(touch->isChecked());
    EXPECT_FALSE(saveButton->isEnabled()) << "до правок сохранять нечего";
    touch->setChecked(true);
    EXPECT_TRUE(saveButton->isEnabled()) << "правка поля делает модель «грязной»";
    // Отложенная запись: до «Сохранить изменения» файл не тронут — иначе «Отмена»
    // не смогла бы вернуть всё как было. Дескриптор закрыт до клика: на Windows
    // открытый файл нельзя заменить при записи (QSaveFile).
    {
        QFile untouched(state.modern);
        ASSERT_TRUE(untouched.open(QIODevice::ReadOnly));
        EXPECT_EQ(untouched.readAll(), original);
    }
    saveButton->click();
    QFile after(state.modern);
    ASSERT_TRUE(after.open(QIODevice::ReadOnly));
    const QByteArray text = after.readAll();
    const auto remote = QJsonDocument::fromJson(text).object();
    EXPECT_TRUE(remote["capabilities"].toObject().value("touch").toBool());
    // Точечная правка: изменилась одна строка, остальной файл тот же.
    QByteArray expected = original;
    expected.replace("\"touch\": false", "\"touch\": true");
    EXPECT_EQ(text, expected);
    EXPECT_FALSE(saveButton->isEnabled()) << "после сохранения изменений нет";
}

// Файл прошлой версии: driver — значение пользователя, он сохраняется; поля format и
// transport из прошлой схемы убираются (формат определяется семейством и данными файла).
TEST(ZoneEditorDialog, ConnectionFieldIsKeptAndFormatIsDropped) {
    // Начинаем со встроенного профиля: в рабочей папке мог остаться испорченный файл.
    const WorkingProfile state("600");
    const auto restore = qScopeGuard([&] { state.restore(); });
    ASSERT_TRUE(state.installBundled());
    const auto remote = QJsonDocument::fromJson(state.builtin()).object();
    ASSERT_FALSE(remote.isEmpty());
    QJsonObject old{remote};
    old["connection"] = QJsonObject{{"transport", "usb-hid"}, {"driver", "hid"}, {"configFormat", "unsupported"}};
    {
        QFile out(state.modern);
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        const QByteArray bytes = QJsonDocument(old).toJson(QJsonDocument::Indented);
        ASSERT_EQ(out.write(bytes), bytes.size());
    }
    const auto error = harmony::app::remoteResources::reload();
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();

    harmony::app::ZoneEditorDialog dialog("600");
    auto* driver = dialog.findChild<QComboBox*>("zoneDriver");
    auto* touch = dialog.findChild<QCheckBox*>("zoneTouch");
    ASSERT_NE(driver, nullptr);
    ASSERT_NE(touch, nullptr);
    EXPECT_EQ(driver->currentData().toString(), "usb-hid") << "старое имя hid переводится на новую схему";
    touch->setChecked(true); // правка отложенная: в файл её пишет «Сохранить изменения»
    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(saveButton, nullptr);
    saveButton->click();

    QFile after(state.modern);
    ASSERT_TRUE(after.open(QIODevice::ReadOnly));
    const auto saved = QJsonDocument::fromJson(after.readAll()).object();
    const auto connection = saved["connection"].toObject();
    EXPECT_EQ(connection.value("driver").toString(), "usb-hid");
    EXPECT_FALSE(connection.contains("format"));
    EXPECT_FALSE(connection.contains("transport"));
    EXPECT_TRUE(saved["capabilities"].toObject().value("touch").toBool());
}

TEST(ZoneEditorDialog, PanelRoleIsChosenFromList) {
    // Диалог читает рабочую папку: её готовит запуск программы (S1), reload перечитывает её.
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("1100");
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* role = dialog.findChild<QComboBox*>("zonePanelRole");
    ASSERT_NE(role, nullptr);
    int selected = -1;
    for (int l = 1; l < layer->count() && selected < 0; ++l) {
        layer->setCurrentIndex(l);
        for (int i = 0; i < canvas->zones().size(); ++i)
            if (canvas->zones()[i].toObject().value("kind") == "ScreenPanel") { selected = i; break; }
    }
    ASSERT_GE(selected, 0);
    canvas->setSelection({selected});
    const QString before = canvas->zones()[selected].toObject().value("role").toString();
    EXPECT_EQ(role->currentData().toString(), before);
    const int other = role->findData(before == "side" ? "band" : "side");
    ASSERT_GE(other, 0);
    role->setCurrentIndex(other);
    ASSERT_TRUE(QMetaObject::invokeMethod(role, "activated", Qt::DirectConnection, Q_ARG(int, other)));
    EXPECT_EQ(canvas->zones()[selected].toObject().value("role").toString(), role->itemData(other).toString());
}

TEST(ZoneEditorDialog, TilesFollowTileAreaAndServiceItemsToggle) {
    // Диалог читает рабочую папку: её готовит запуск программы (S1), reload перечитывает её.
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("900");
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(layer, nullptr);
    layer->setCurrentIndex(1);
    // На экране рамка — зона плиток; по умолчанию она обнимает плитки.
    ASSERT_TRUE(canvas->screen().has_value());
    const QRectF area = *canvas->screen();
    const auto tileRects = [canvas] {
        QList<QRectF> rects;
        for (const auto& value : canvas->zones())
            if (value.toObject().value("kind") == "ScreenSlot")
                rects.append(harmony::app::zoneEditing::rectOf(value.toObject()));
        return rects;
    };
    for (const QRectF& r : tileRects()) EXPECT_TRUE(area.contains(r));

    // Зона плиток уменьшена полями X, Y, W, H: плитки сразу ложатся в неё.
    canvas->setSelection({harmony::app::ZoneCanvas::SCREEN_ITEM});
    const QRectF smaller = area.adjusted(10, 20, -10, -10);
    const QList<qreal> values{smaller.x(), smaller.y(), smaller.width(), smaller.height()};
    for (int i = 0; i < 4; ++i) {
        auto* box = dialog.findChild<QDoubleSpinBox*>(QStringLiteral("zoneRect%1").arg(i));
        ASSERT_NE(box, nullptr);
        box->setValue(values[i]);
    }
    auto* width = dialog.findChild<QDoubleSpinBox*>("zoneRect2");
    ASSERT_TRUE(QMetaObject::invokeMethod(width, "editingFinished", Qt::DirectConnection));
    ASSERT_TRUE(canvas->screen().has_value());
    EXPECT_EQ(*canvas->screen(), smaller);
    for (const QRectF& r : tileRects()) EXPECT_TRUE(smaller.contains(r)) << r.x() << " " << r.y();

    // Батарея: флажок отражает данные профиля. В профиле 900 ячейка Battery есть
    // (решение владельца 26.11 — значок рисуется ячейкой), поэтому флажок начально
    // отмечен; снятый убирает ячейку, возвращённый — добавляет снова.
    auto* battery = dialog.findChild<QCheckBox*>("zoneServiceBattery");
    ASSERT_NE(battery, nullptr);
    EXPECT_TRUE(battery->isChecked());
    const auto count = [canvas] {
        int n = 0;
        for (const auto& value : canvas->zones()) n += value.toObject().value("id") == "Battery";
        return n;
    };
    EXPECT_EQ(count(), 1);
    battery->setChecked(false);
    EXPECT_EQ(count(), 0);
    battery->setChecked(true);
    EXPECT_EQ(count(), 1);
}

// Настройка служебных надписей по-экранно (решение владельца 08.12.2026, уточнение 08.12):
// снятие флажка убирает ячейку только у открытого экрана, остальные экраны хранят свои;
// поля положения правят ячейку открытого экрана и не пересчитываются на другие.
TEST(ZoneEditorDialog, ServiceLabelsArePerScreen) {
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("900");
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(layer, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_GE(layer->count(), 3) << "у 900 корпус и три экрана";
    auto* battery = dialog.findChild<QCheckBox*>("zoneServiceBattery");
    ASSERT_NE(battery, nullptr);

    const auto countBattery = [canvas] {
        int n = 0;
        for (const auto& value : canvas->zones()) n += value.toObject().value("id") == "Battery";
        return n;
    };
    const auto batteryX = [canvas] {
        std::optional<qreal> x;
        for (const auto& value : canvas->zones())
            if (value.toObject().value("id") == "Battery") x = harmony::app::zoneEditing::rectOf(value.toObject()).x();
        return x;
    };

    // Экран 1: снятие флажка убирает батарею только с него.
    layer->setCurrentIndex(1);
    QApplication::processEvents();
    EXPECT_TRUE(battery->isChecked());
    battery->setChecked(false);
    EXPECT_EQ(countBattery(), 0);

    // Экран 2 хранит свою батарею: флажок снова отмечен, ячейка на месте.
    layer->setCurrentIndex(2);
    QApplication::processEvents();
    EXPECT_TRUE(battery->isChecked()) << "надписи по-экранно: другие экраны не тронуты";
    EXPECT_EQ(countBattery(), 1);
    const qreal otherX = batteryX().value_or(-1);

    // Поля положения правят открытый экран: на экране 1 батарея возвращается и движется.
    layer->setCurrentIndex(1);
    QApplication::processEvents();
    EXPECT_FALSE(battery->isChecked());
    battery->setChecked(true);
    EXPECT_EQ(countBattery(), 1);
    auto* x = dialog.findChild<QDoubleSpinBox*>("zoneServiceBatteryX");
    ASSERT_NE(x, nullptr);
    x->setValue(50);
    ASSERT_TRUE(QMetaObject::invokeMethod(x, "editingFinished", Qt::DirectConnection));
    EXPECT_EQ(batteryX().value_or(-2), 50);

    // Позиция экрана 2 не пересчитана под правку экрана 1.
    layer->setCurrentIndex(2);
    QApplication::processEvents();
    EXPECT_EQ(batteryX().value_or(-2), otherX);

    // Размер служебной надписи: поле показывает эффективный размер (свой `textSize`
    // либо унаследованный от пульта); 0 в поле — «авто», ключ `textSize` убирается.
    auto* size = dialog.findChild<QSpinBox*>("zoneServiceBatterySize");
    ASSERT_NE(size, nullptr);
    EXPECT_GT(size->value(), 0) << "поле показывает эффективный размер, а не «авто»";
    size->setValue(20);
    std::optional<double> textSize;
    for (const auto& value : canvas->zones())
        if (value.toObject().value("id") == "Battery") textSize = value.toObject().value("textSize").toDouble();
    EXPECT_EQ(textSize.value_or(-1), 20);
    size->setValue(0);
    bool keyGone = true;
    for (const auto& value : canvas->zones())
        if (value.toObject().value("id") == "Battery") keyGone = !value.toObject().contains("textSize");
    EXPECT_TRUE(keyGone) << "0 — авто: ключ textSize убирается, работает общий fonts пульта";
    EXPECT_GT(size->value(), 0) << "после «авто» поле снова показывает унаследованный размер";
}

// П. 2.4 (владелец 08.12.2026): «Применить ко всем экранам» копирует флажок и значения
// надписи открытого экрана на все экраны; исключения остаются поштучными правками.
TEST(ZoneEditorDialog, ServiceLabelsApplyToAllScreens) {
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("900");
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(layer, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_GE(layer->count(), 3) << "у 900 корпус и три экрана";
    auto* battery = dialog.findChild<QCheckBox*>("zoneServiceBattery");
    auto* applyAll = dialog.findChild<QPushButton*>("zoneServiceApplyAll");
    ASSERT_NE(battery, nullptr);
    ASSERT_NE(applyAll, nullptr);

    layer->setCurrentIndex(1);
    QApplication::processEvents();
    battery->setChecked(true);
    auto* x = dialog.findChild<QDoubleSpinBox*>("zoneServiceBatteryX");
    ASSERT_NE(x, nullptr);
    x->setValue(37);
    ASSERT_TRUE(QMetaObject::invokeMethod(x, "editingFinished", Qt::DirectConnection));
    applyAll->click();
    QApplication::processEvents();

    for (int i = 1; i < layer->count(); ++i) {
        layer->setCurrentIndex(i);
        QApplication::processEvents();
        EXPECT_TRUE(battery->isChecked()) << "экран " << i;
        auto* bx = dialog.findChild<QDoubleSpinBox*>("zoneServiceBatteryX");
        ASSERT_NE(bx, nullptr);
        EXPECT_NEAR(bx->value(), 37, 0.5) << "экран " << i;
    }
}

TEST(ZoneEditorDialog, CommonTileAreaMovesTilesOnAllScreens) {
    // Диалог читает рабочую папку: её готовит запуск программы (S1), reload перечитывает её.
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("900"); // у всех экранов 900 одна зона плиток
    auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* own = dialog.findChild<QCheckBox*>("zoneOwnArea");
    ASSERT_NE(own, nullptr);
    ASSERT_GE(layer->count(), 3);
    layer->setCurrentIndex(1);
    EXPECT_FALSE(own->isChecked());
    ASSERT_TRUE(canvas->screen().has_value());
    const QRectF smaller = canvas->screen()->adjusted(0, 20, 0, 0);
    canvas->setSelection({harmony::app::ZoneCanvas::SCREEN_ITEM});
    auto* y = dialog.findChild<QDoubleSpinBox*>("zoneRect1");
    auto* h = dialog.findChild<QDoubleSpinBox*>("zoneRect3");
    y->setValue(smaller.y());
    h->setValue(smaller.height());
    ASSERT_TRUE(QMetaObject::invokeMethod(h, "editingFinished", Qt::DirectConnection));
    // Другой экран без своей зоны получил ту же зону.
    layer->setCurrentIndex(2);
    ASSERT_TRUE(canvas->screen().has_value());
    EXPECT_EQ(*canvas->screen(), smaller);
    // Своя зона: правка открытого экрана других не трогает.
    own->setChecked(true);
    canvas->setSelection({harmony::app::ZoneCanvas::SCREEN_ITEM});
    y->setValue(smaller.y() + 10);
    h->setValue(smaller.height() - 10);
    ASSERT_TRUE(QMetaObject::invokeMethod(h, "editingFinished", Qt::DirectConnection));
    layer->setCurrentIndex(1);
    EXPECT_EQ(*canvas->screen(), smaller);
}

TEST(ZoneEditorDialog, SelectAllSelectsEveryZoneOfLayer) {
    // Диалог читает рабочую папку: её готовит запуск программы (S1), reload перечитывает её.
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    harmony::app::ZoneEditorDialog dialog("1000");
    auto* action = dialog.findChild<QAction*>(QStringLiteral("selectAll"));
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(action, nullptr);
    ASSERT_NE(canvas, nullptr);
    const int zones = canvas->zones().size();
    ASSERT_GT(zones, 0);
    EXPECT_TRUE(action->isEnabled()); // в слое корпуса есть зоны
    action->trigger();
    ASSERT_EQ(canvas->selection().size(), zones);
    for (int i = 0; i < zones; ++i) EXPECT_TRUE(canvas->selection().contains(i));
}

// V0: первая запись модели со старым remote.json — появляется profile.json, старый файл в .bak.
// V4.1: редактор показывает весь каталог, а файл оформления создаёт действием,
// сам редактор при выборе модели ничего не пишет.
// Решение владельца (02.12): модель с картинкой без файла профиля можно править, файл
// создаётся при первом сохранении. Проверено рисованием зоны и действием «Сохранить».
TEST(ZoneEditorDialog, ZonesWithoutProfileFileAreSavedByCreatingTheFile) {
    const QString root = harmony::app::remoteResources::folder();
    const QString model = QStringLiteral("photomodelfiletest");
    const QString profile = QDir(root).filePath(harmony::testpaths::profileKey(model));
    const auto restore = qScopeGuard([&] {
        QFile::remove(profile);
        QDir().rmdir(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/") + model));
    });

    const QByteArray photoBytes = harmony::app::remoteResources::data(harmony::testpaths::builtinPhoto("600"));
    ASSERT_FALSE(photoBytes.isEmpty());
    ASSERT_TRUE(QDir().mkpath(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/") + model)));
    QFile photo(QDir(root).filePath(harmony::testpaths::photoKey(model)));
    ASSERT_TRUE(photo.open(QIODevice::WriteOnly));
    ASSERT_EQ(photo.write(photoBytes), photoBytes.size());
    photo.close();
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());   // запуск программы
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());

    harmony::app::ZoneEditorDialog dialog(model);
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(saveButton, nullptr);
    EXPECT_FALSE(QFileInfo::exists(profile)) << "редактор не создаёт файл при выборе модели";

    // Центр холста: точка внутри слоя, где нет зоны, — там рисуется новая.
    canvas->resize(800, 600);
    canvas->fitView();
    const QRectF layer = canvas->visibleLayerRect();
    const QPoint empty = canvas->rect().center();
    ASSERT_TRUE(layer.contains(QPointF(empty))) << "центр холста вне слоя";
    ASSERT_EQ(canvas->itemAt(QPointF(empty)), harmony::app::ZoneCanvas::NO_ITEM);
    canvas->setDrawMode(true);
    const auto send = [canvas](QEvent::Type type, const QPoint& pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, pos, pos, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas, &event);
    };
    send(QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, empty + QPoint(40, 30), Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, empty + QPoint(40, 30), Qt::LeftButton, Qt::NoButton);
    ASSERT_EQ(canvas->zones().size(), 1) << "правка без файла разрешена";

    saveButton->click();
    ASSERT_TRUE(QFileInfo::exists(profile)) << "первое сохранение создаёт файл";
    const auto saved = harmony::app::remoteResources::readRemote(model, root).remote;
    EXPECT_EQ(saved.value("id").toString(), model);
    EXPECT_EQ(saved.value("hardware").toObject().value("zones").toArray().size(), 1)
        << "в созданный файл попала нарисованная зона";
    EXPECT_EQ(saved.value("capabilities").toObject().keys(), QStringList{QStringLiteral("touch")});
}

TEST(ZoneEditorDialog, EditorListsWholeCatalogAndCopiesProfileFromSample) {
    const QString root = harmony::app::remoteResources::folder();
    const QString sample = QStringLiteral("600");
    const QString copyTarget = QStringLiteral("copytarget");
    const QString stubTarget = QStringLiteral("stubtarget");
    const WorkingProfile state(sample);
    const auto restore = qScopeGuard([&] {
        state.restore();
        for (const QString& target : {copyTarget, stubTarget}) {
            for (const QString& name : {harmony::app::remoteResources::kProfileFile, harmony::app::remoteResources::kPhotoFile})
                QFile::remove(QDir(root).filePath(harmony::testpaths::modelKey(target, name)));
            QDir().rmdir(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/") + target));
        }
    });
    ASSERT_TRUE(state.installBundled());

    // Папки целевых моделей есть, файлов профиля в них нет.
    const QByteArray photoBytes = harmony::app::remoteResources::data(harmony::testpaths::builtinPhoto(sample));
    ASSERT_FALSE(photoBytes.isEmpty());
    for (const QString& target : {copyTarget, stubTarget}) {
        ASSERT_TRUE(QDir().mkpath(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/") + target)));
        QFile photo(QDir(root).filePath(harmony::testpaths::photoKey(target)));
        ASSERT_TRUE(photo.open(QIODevice::WriteOnly));
        ASSERT_EQ(photo.write(photoBytes), photoBytes.size());
        photo.close();
    }
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());

    harmony::app::ZoneEditorDialog dialog(copyTarget);
    auto* modelBox = dialog.findChild<QComboBox*>("zoneModel");
    auto* sampleBox = dialog.findChild<QComboBox*>("zoneSampleSource");
    // V4.1: действия «Создать оформление» нет — файл создаёт первое сохранение (решение владельца 02.12).
    auto* createFromSample = dialog.findChild<QPushButton*>("zoneCreateFromSample");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(modelBox, nullptr);
    ASSERT_NE(sampleBox, nullptr);
    EXPECT_EQ(dialog.findChild<QPushButton*>("zoneCreateProfile"), nullptr)
        << "файл создаёт первое сохранение, отдельного действия нет";
    ASSERT_NE(createFromSample, nullptr);
    ASSERT_NE(canvas, nullptr);

    bool catalogOnly = false;
    for (int index = 0; index < modelBox->count(); ++index)
        catalogOnly = catalogOnly || modelBox->itemData(index).toString() == QStringLiteral("525");
    EXPECT_TRUE(catalogOnly) << "модель каталога без папки оформления в списке редактора";

    const QString copied = QDir(root).filePath(harmony::testpaths::profileKey(copyTarget));
    EXPECT_FALSE(QFileInfo::exists(copied)) << "редактор не создаёт файл сам: его создаёт действие";
    EXPECT_TRUE(canvas->zones().isEmpty()) << "модель без профиля показана пустой";

    // «Создать по образцу…»: копируется папка выбранной модели, внутри меняется только id.
    sampleBox->setCurrentIndex(sampleBox->findData(sample));
    createFromSample->click();
    ASSERT_TRUE(QFileInfo::exists(copied));
    const auto copy = harmony::app::remoteResources::readRemote(copyTarget, root).remote;
    EXPECT_EQ(copy.value("id").toString(), copyTarget);
    EXPECT_EQ(copy.value("hardware").toObject().value("zones").toArray().size(),
              QJsonDocument::fromJson(state.builtin()).object().value("hardware").toObject().value("zones").toArray().size())
        << "зоны перенесены из образца";
    EXPECT_FALSE(canvas->zones().isEmpty()) << "редактор показал скопированное оформление";
    EXPECT_EQ(harmony::app::remoteResources::readRemote(sample, root).remote.value("id").toString(), sample)
        << "образец не меняется";

    // Модель с одной картинкой без профиля: редактор показывает её пустой, файл создаёт
    // первое сохранение (проверяется в тесте ZonesWithoutProfileFileAreSavedByCreatingTheFile).
    modelBox->setCurrentIndex(modelBox->findData(stubTarget));
    const QString stub = QDir(root).filePath(harmony::testpaths::profileKey(stubTarget));
    EXPECT_FALSE(QFileInfo::exists(stub)) << "редактор не пишет файл при выборе модели";
}

TEST(ZoneEditorDialog, LegacyFileIsAdoptedOnFirstSave) {
    // Рабочая папка живёт между прогонами: начинаем со встроенного профиля и сами
    // раскладываем его под старым именем — от прошлого состояния ничего не зависит.
    const WorkingProfile state("600");
    const auto restore = qScopeGuard([&] { state.restore(); });
    ASSERT_TRUE(state.installLegacyOnly());
    const auto error = harmony::app::remoteResources::reload();
    ASSERT_TRUE(error.isEmpty()) << error.toStdString();
    ASSERT_FALSE(harmony::app::remoteResources::remote("600").isEmpty());

    harmony::app::ZoneEditorDialog dialog("600");
    auto* touch = dialog.findChild<QCheckBox*>("zoneTouch");
    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(touch, nullptr);
    ASSERT_NE(saveButton, nullptr);
    touch->setChecked(true); // поле правится отложенно: запись при «Сохранить изменения»

    saveButton->click();
    EXPECT_TRUE(QFileInfo::exists(state.modern)) << "запись пошла в новое имя";
    EXPECT_TRUE(QFileInfo::exists(state.backup)) << "старый файл не потерян";
    EXPECT_FALSE(QFileInfo::exists(state.legacy));
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    EXPECT_TRUE(harmony::app::remoteResources::remote("600")
                    .value("capabilities").toObject().value("touch").toBool());
}

// V6c (`zoneEditor:E7`): поля содержимого плитки в свойствах ячейки. Проверены три вещи
// шага: поле пишет ключ в ячейку, «Сбросить» удаляет ключ, и рядом с полем видно, откуда
// взято значение. Источник значения проверяется по свойству метки (`styleLevel`), потому что
// текст метки переводится.
namespace {
class ContentFieldsTest : public testing::Test {
protected:
    // Редактор читает профиль модели из рабочей папки ресурсов: тестовый профиль пишется
    // в folder() и удаляется после теста.
    harmony::app::ZoneEditorDialog* dialog = nullptr;
    harmony::app::ZoneCanvas* canvas = nullptr;
    int cell = -1;

    /// Профиль тестовой модели: экран с ячейкой `ScreenSlot`, подписью шапки (`ScreenLabel`)
    /// и панелью без подписи; значения на уровнях `cell` экрана и `tiles`.
    void open(const QJsonObject& screenCell, const QJsonObject& tiles,
              const QJsonObject& fonts = QJsonObject(), const QJsonObject& cellStyle = QJsonObject()) {
        const QString root = harmony::app::remoteResources::folder();
        ASSERT_TRUE(QDir().mkpath(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/contentfixture"))));
        // Проверка профиля сравнивает `hardware.size` с размером png, поэтому единицы слоя
        // берутся из картинки тестовой модели.
        const QByteArray photo = harmony::app::remoteResources::data(harmony::testpaths::builtinPhoto("1100"));
        ASSERT_FALSE(photo.isEmpty());
        const QSize pixels = QImage::fromData(photo).size();
        ASSERT_GT(pixels.width(), 0);
        const QJsonArray units{pixels.width(), pixels.height()};
        write(QDir(root).filePath(harmony::testpaths::photoKey("contentfixture")), photo);

        // Старый профиль может содержать индивидуальные поля плитки.
        QJsonObject slot{{"id", "slot1"}, {"kind", "ScreenSlot"}, {"rect", QJsonArray{5, 5, 40, 40}}};
        for (auto it = cellStyle.constBegin(); it != cellStyle.constEnd(); ++it)
            slot.insert(it.key(), it.value());
        const QJsonObject remote{
            {"schemaVersion", 2},
            {"id", "contentfixture"},
            {"name", "Content fixture"},
            {"display", QJsonObject{{"rect", QJsonArray{0, 0, pixels.width(), pixels.height()}}}},
            {"hardware", QJsonObject{{"image", harmony::app::remoteResources::kPhotoFile},
                                     {"size", units}, {"zones", QJsonArray{}}}},
            {"fonts", fonts},
            {"tiles", tiles},
            {"screens", QJsonArray{QJsonObject{
                {"id", "test"},
                {"ref", units},
                {"cell", screenCell},
                {"cells", QJsonArray{slot,
                    QJsonObject{{"id", "slot2"}, {"kind", "ScreenSlot"}, {"rect", QJsonArray{50, 5, 40, 40}}},
                    QJsonObject{
                    {"id", "Title"}, {"kind", "ScreenLabel"},
                    {"rect", QJsonArray{5, 50, 60, 14}}}}}},
            }},
        };
        write(QDir(root).filePath(harmony::testpaths::profileKey("contentfixture")),
              QJsonDocument(remote).toJson());
        ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());

        dialog = new harmony::app::ZoneEditorDialog("contentfixture");
        dialog->show();
        QApplication::processEvents();
        auto* layer = dialog->findChild<QComboBox*>("zoneLayer");
        canvas = dialog->findChild<harmony::app::ZoneCanvas*>();
        ASSERT_NE(layer, nullptr);
        ASSERT_NE(canvas, nullptr);
        // Список слоёв показывает раскладку тестового экрана; в списке нет данных — слой
        // выбирается по индексу, как это делает пользователь.
        for (int i = 1; i < layer->count() && cell < 0; ++i) {
            layer->setCurrentIndex(i);
            for (int z = 0; z < canvas->zones().size(); ++z) {
                if (canvas->zones()[z].toObject().value("kind").toString() == QLatin1String("ScreenSlot")) {
                    cell = z;
                    break;
                }
            }
        }
        ASSERT_GE(cell, 0) << "раскладка тестового экрана не показана в списке слоёв";
        canvas->setSelection({cell});
    }

    void write(const QString& path, const QByteArray& bytes) {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        ASSERT_EQ(file.write(bytes), bytes.size());
        file.close();
    }

    /// Выбрать значение в списке так, как это делает пользователь (сигнал `activated`).
    void choose(const QString& name, const QString& value) {
        auto* box = dialog->findChild<QComboBox*>(name);
        ASSERT_NE(box, nullptr) << name.toStdString();
        const int index = box->findData(value);
        ASSERT_GE(index, 0) << value.toStdString();
        box->setCurrentIndex(index);
        ASSERT_TRUE(QMetaObject::invokeMethod(box, "activated", Qt::DirectConnection, Q_ARG(int, index)));
    }

    /// Уровень, который показал подписанный источник значения.
    QString sourceOf(const QString& labelName) const {
        auto* label = dialog->findChild<QLabel*>(labelName);
        EXPECT_NE(label, nullptr) << "нет подписи источника у поля " << labelName.toStdString();
        return label ? label->property("styleLevel").toString() : QString();
    }

    /// Выбрать зону слоя по виду и id — так же, как это делает пользователь; вернуть индекс.
    int selectZone(const QString& kind, const QString& id) {
        const auto zones = canvas->zones();
        for (int i = 0; i < zones.size(); ++i) {
            const auto zone = zones[i].toObject();
            if (zone.value("kind").toString() == kind && zone.value("id").toString() == id) {
                canvas->setSelection({i});
                return i;
            }
        }
        ADD_FAILURE() << "нет зоны " << kind.toStdString() << " " << id.toStdString();
        return -1;
    }

    /// Значение поля размера текста: пиксели, которые сейчас даёт рендер.
    int textSize() const {
        auto* spin = dialog->findChild<QSpinBox*>("zoneTextSize");
        EXPECT_NE(spin, nullptr) << "нет поля размера текста";
        return spin ? spin->value() : -1;
    }

    /// Ввести размер текста так, как это делает пользователь: число и потеря фокуса.
    void typeTextSize(int value) {
        auto* spin = dialog->findChild<QSpinBox*>("zoneTextSize");
        ASSERT_NE(spin, nullptr) << "нет поля размера текста";
        spin->setValue(value);
        ASSERT_TRUE(QMetaObject::invokeMethod(spin, "editingFinished", Qt::DirectConnection));
    }

    /// Профиль тестовой модели в том виде, в каком его записал редактор. Правки полей
    /// отложенные, поэтому сначала «Сохранить изменения» — как если бы нажал владелец.
    QJsonObject savedProfile() {
        auto* save = dialog->findChild<QPushButton*>("zoneSave");
        if (save == nullptr) {
            ADD_FAILURE() << "нет кнопки «Сохранить изменения»";
            return {};
        }
        save->click();
        QApplication::processEvents();
        const QString root = harmony::app::remoteResources::folder();
        QFile file(QDir(root).filePath(harmony::testpaths::profileKey("contentfixture")));
        if (!file.open(QIODevice::ReadOnly)) return {};
        return QJsonDocument::fromJson(file.readAll()).object();
    }

    /// Экран тестовой модели в записанном профиле.
    QJsonObject savedScreen() {
        const auto screens = savedProfile().value(QStringLiteral("screens")).toArray();
        return screens.isEmpty() ? QJsonObject() : screens.first().toObject();
    }

    /// Убрать тестовую модель и перечитать ресурсы: следующий тест видит чистый каталог.
    void TearDown() override {
        const QString root = harmony::app::remoteResources::folder();
        QDir(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/contentfixture"))).removeRecursively();
        harmony::app::remoteResources::reload();
        delete dialog;
    }
};
} // namespace

TEST_F(ContentFieldsTest, ScreenStyleDoesNotDependOnSelectionOrChangeIndividualTiles) {
    open(QJsonObject{{"iconPosition", "left"}}, QJsonObject{{"textLines", 1}, {"textSize", 12}},
         {}, QJsonObject{{"textSize", 25}, {"color", "#010203"}});
    const auto original = savedScreen().value("cells");
    canvas->setSelection({});
    auto* own = dialog->findChild<QCheckBox*>("zoneOwnTiles");
    auto* size = dialog->findChild<QSpinBox*>("screenTileTextSize");
    ASSERT_NE(own, nullptr);
    ASSERT_NE(size, nullptr);
    EXPECT_TRUE(own->isChecked());
    EXPECT_EQ(size->value(), 12);
    EXPECT_EQ(sourceOf("screenTileIconPositionSource"), "screen");
    EXPECT_EQ(sourceOf("screenTileTextLinesSource"), "tiles");
    size->setValue(16);
    selectZone("ScreenSlot", "slot2");
    EXPECT_EQ(size->value(), 16);
    choose("screenTileContent", "text");
    choose("screenTileTextLines", "2");
    choose("screenTileTextWeight", "normal");
    const auto style = savedScreen().value("cell").toObject();
    EXPECT_EQ(style.value("textSize").toInt(), 16);
    EXPECT_EQ(style.value("content").toString(), "text");
    EXPECT_EQ(style.value("textWeight").toString(), "normal");
    EXPECT_EQ(style.value("textLines").toInt(), 2);
    EXPECT_EQ(savedScreen().value("cells"), original);
    EXPECT_EQ(savedProfile().value("tiles").toObject().value("textSize").toInt(), 12);
    auto* reset = dialog->findChild<QToolButton*>("screenTileTextLinesReset");
    ASSERT_NE(reset, nullptr);
    reset->click();
    EXPECT_FALSE(savedScreen().value("cell").toObject().contains("textLines"));
    EXPECT_EQ(sourceOf("screenTileTextLinesSource"), "tiles");
    EXPECT_EQ(sourceOf("screenTileTextSizeSource"), "screen");
    own->setChecked(false);
    EXPECT_TRUE(savedScreen().value("cell").toObject().isEmpty());
    EXPECT_EQ(savedScreen().value("cells"), original);
    EXPECT_EQ(size->value(), 12);
}

TEST_F(ContentFieldsTest, TextSizeAloneSelectsOwnScreenStyle) {
    open(QJsonObject{{"textSize", 16}}, {});
    auto* own = dialog->findChild<QCheckBox*>("zoneOwnTiles");
    ASSERT_NE(own, nullptr);
    EXPECT_TRUE(own->isChecked());
    own->setChecked(false);
    auto* size = dialog->findChild<QSpinBox*>("remoteTileTextSize");
    ASSERT_NE(size, nullptr);
    EXPECT_EQ(size->value(), size->minimum());
    size->setValue(15);
    EXPECT_EQ(savedProfile().value("tiles").toObject().value("textSize").toInt(), 15);
    EXPECT_FALSE(savedScreen().value("cell").toObject().contains("textSize"));
    auto* reset = dialog->findChild<QToolButton*>("remoteTileTextSizeReset");
    ASSERT_NE(reset, nullptr);
    reset->click();
    EXPECT_FALSE(savedProfile().value("tiles").toObject().contains("textSize"));
}

TEST_F(ContentFieldsTest, TextSizeFieldIsShownForALabelAndNamesTheFontGroup) {
    // Подпись шапки `Title` — группа `fonts.header`: 19 px. Поле видно и у подписи,
    // а не только у плитки.
    open({}, {}, QJsonObject{{"header", QJsonObject{{"size", 19}, {"weight", "bold"}}}});
    selectZone("ScreenLabel", "Title");
    EXPECT_EQ(textSize(), 19);
    EXPECT_EQ(sourceOf("zoneTextSizeSource"), "fonts");
}

TEST_F(ContentFieldsTest, TextSizeFieldWritesTheLabelSizeToTheCell) {
    open({}, {}, QJsonObject{{"header", QJsonObject{{"size", 19}, {"weight", "bold"}}}});
    const int label = selectZone("ScreenLabel", "Title");
    ASSERT_GE(label, 0);
    typeTextSize(14);
    EXPECT_EQ(canvas->zones()[label].toObject().value("textSize").toInt(), 14)
        << "число пишется в подпись";
}

// V6f (решение владельца 29.11): текст плитки без значка — по центру. В редакторе значок
// конкретной активности неизвестен, поэтому по данным: `content: text` — центр, иначе
// положение значка (`left` → слева).
TEST_F(ContentFieldsTest, TextOnlyTileShowsCenteredAlignEvenWhenTheIconPositionIsLeft) {
    open(QJsonObject{{"iconPosition", "left"}, {"content", "text"}}, {});
    auto* box = dialog->findChild<QComboBox*>("screenTileTextAlign");
    ASSERT_NE(box, nullptr);
    EXPECT_EQ(box->currentData().toString(), "center");
}

// П. 1.5 (владелец 08.12.2026): «Листание» и «Направление листания» пишут `display.navigation`.
TEST_F(ContentFieldsTest, NavigationFieldsWriteDisplayNavigation) {
    open({}, {});
    auto* mode = dialog->findChild<QComboBox*>("zoneNavMode");
    auto* axis = dialog->findChild<QComboBox*>("zoneNavAxis");
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(axis, nullptr);
    EXPECT_EQ(mode->currentData().toString(), "pages");
    EXPECT_EQ(axis->currentData().toString(), "vertical");
    mode->setCurrentIndex(1);
    ASSERT_TRUE(QMetaObject::invokeMethod(mode, "activated", Qt::DirectConnection, Q_ARG(int, 1)));
    axis->setCurrentIndex(1);
    ASSERT_TRUE(QMetaObject::invokeMethod(axis, "activated", Qt::DirectConnection, Q_ARG(int, 1)));
    const auto nav = savedProfile().value("display").toObject().value("navigation").toObject();
    EXPECT_EQ(nav.value("mode").toString(), "scroll");
    EXPECT_EQ(nav.value("axis").toString(), "horizontal");
}

// Стили ячейки («Стиль плитки», «Содержимое ячейки», «Подпись ячейки») переехали на
// вкладку «Экраны» (решение владельца 08.12.2026): проверки их видимости включаются на ней.
static void openScreensTab(harmony::app::ZoneEditorDialog& dialog) {
    auto* tabs = dialog.findChild<QTabWidget*>("zoneTabs");
    EXPECT_NE(tabs, nullptr);
    if (tabs == nullptr) return;
    tabs->setCurrentIndex(1);
    QApplication::processEvents();
}

/// Раздел «Ячейка» вкладки «Экраны» (вариант A, 08.12.2026): исключения для выделенной ячейки —
/// стиль, содержимое, подпись. Кнопка видна, пока ячейка выделена; тест открывает её сам.
static void openCellSection(harmony::app::ZoneEditorDialog& dialog) {
    auto* button = dialog.findChild<QPushButton*>("zoneSection4");
    ASSERT_NE(button, nullptr) << "нет кнопки раздела «Ячейка»";
    button->click();
    QApplication::processEvents();
}

// Решение владельца 29.11: один шрифт на весь текст пульта. Старые роли в файле сводятся
// к одному значению, а правка поля заменяет блок `fonts` одним объектом `{size, weight}`.
TEST_F(ContentFieldsTest, OneFontFieldShowsAndWritesTheSingleFont) {
    open({}, {}, QJsonObject{{"header", QJsonObject{{"size", 19}, {"weight", "bold"}}},
                             {"clock", QJsonObject{{"size", 13}, {"weight", "bold"}}}});
    auto* size = dialog->findChild<QSpinBox*>("zoneFontSize");
    auto* bold = dialog->findChild<QCheckBox*>("zoneFontBold");
    ASSERT_NE(size, nullptr) << "нет поля размера шрифта пульта";
    ASSERT_NE(bold, nullptr) << "нет поля жирного шрифта";
    EXPECT_EQ(size->value(), 13) << "старые роли сводятся к одному размеру тела";
    EXPECT_TRUE(bold->isChecked());

    size->setValue(17);
    ASSERT_TRUE(QMetaObject::invokeMethod(size, "editingFinished", Qt::DirectConnection));
    bold->setChecked(false);

    const auto fonts = savedProfile().value("fonts").toObject();
    EXPECT_EQ(fonts.value("size").toInt(), 17);
    EXPECT_EQ(fonts.value("weight").toString(), "normal");
    EXPECT_FALSE(fonts.contains("header")) << "старые роли заменены одним шрифтом";
    EXPECT_FALSE(fonts.contains("clock"));
}

TEST_F(ContentFieldsTest, ColoursAndPictureBelongToScreenButCaptionsAreIndividual) {
    open(QJsonObject{{"textSize", 14}}, {});
    openScreensTab(*dialog); // стили ячейки — на вкладке «Экраны», раздел «Ячейка»
    openCellSection(*dialog);
    expandAccordionGroups(dialog); // поля групп видны: группа «Положение и размер» развёрнута
    auto* fill = dialog->findChild<QLineEdit*>("screenTileColor");
    auto* border = dialog->findChild<QLineEdit*>("screenTileBorder");
    auto* text = dialog->findChild<QLineEdit*>("screenTileTextColor");
    auto* picture = dialog->findChild<QLineEdit*>("screenTileImage");
    ASSERT_NE(fill, nullptr) << "нет поля заливки";
    ASSERT_NE(border, nullptr) << "нет поля рамки";
    ASSERT_NE(text, nullptr) << "нет поля цвета текста";
    ASSERT_NE(picture, nullptr) << "нет поля картинки плитки";

    fill->setText("#112233");
    ASSERT_TRUE(QMetaObject::invokeMethod(fill, "editingFinished", Qt::DirectConnection));
    border->setText("#445566");
    ASSERT_TRUE(QMetaObject::invokeMethod(border, "editingFinished", Qt::DirectConnection));
    text->setText("#778899");
    ASSERT_TRUE(QMetaObject::invokeMethod(text, "editingFinished", Qt::DirectConnection));
    picture->setText("sprites/tile_900.png");
    ASSERT_TRUE(QMetaObject::invokeMethod(picture, "editingFinished", Qt::DirectConnection));

    auto zone = savedScreen().value("cell").toObject();
    EXPECT_EQ(zone.value("color").toString(), "#112233");
    EXPECT_EQ(zone.value("border").toString(), "#445566");
    EXPECT_EQ(zone.value("textColor").toString(), "#778899");
    EXPECT_EQ(zone.value("image").toString(), "sprites/tile_900.png");

    // Поле «Вписать картинку» (UI7): слово из списка значений `imageFit`, пишется в экран.
    auto* fit = dialog->findChild<QComboBox*>("screenTileFit");
    ASSERT_NE(fit, nullptr) << "нет списка «Вписать картинку»";
    ASSERT_EQ(fit->itemData(0).toString(), "stretch");
    ASSERT_EQ(fit->itemData(1).toString(), "contain");
    ASSERT_EQ(fit->itemData(2).toString(), "cover");
    fit->setCurrentIndex(1);
    ASSERT_TRUE(QMetaObject::invokeMethod(fit, "activated", Qt::DirectConnection,
                                          Q_ARG(int, fit->currentIndex())));
    EXPECT_EQ(savedScreen().value("cell").toObject().value("imageFit").toString(), "contain");
    auto* reset = dialog->findChild<QToolButton*>("screenTileFitReset");
    ASSERT_NE(reset, nullptr);
    reset->click();
    EXPECT_FALSE(savedScreen().value("cell").toObject().contains("imageFit")) << "«Сбросить» убирает ключ";

    selectZone("ScreenSlot", "slot1");
    openCellSection(*dialog);
    expandAccordionGroups(dialog);
    // «Подпись» (UI7): текст ячейки пишется прямо, на слое «Корпус» строка скрыта.
    auto* label = dialog->findChild<QLineEdit*>("zoneLabel");
    auto* labelRow = dialog->findChild<QWidget*>("zoneLabelRow");
    ASSERT_NE(label, nullptr);
    ASSERT_NE(labelRow, nullptr);
    EXPECT_TRUE(labelRow->isVisible()) << "у экрана подпись есть";
    label->setText("Power");
    ASSERT_TRUE(QMetaObject::invokeMethod(label, "editingFinished", Qt::DirectConnection));
    EXPECT_EQ(canvas->zones()[cell].toObject().value("label").toString(), "Power");
    auto* labelReset = dialog->findChild<QToolButton*>("zoneLabelReset");
    ASSERT_NE(labelReset, nullptr);
    labelReset->click();
    EXPECT_FALSE(canvas->zones()[cell].toObject().contains("label")) << "«Сбросить» убирает подпись";

    fill->clear();
    ASSERT_TRUE(QMetaObject::invokeMethod(fill, "editingFinished", Qt::DirectConnection));
    zone = savedScreen().value("cell").toObject();
    EXPECT_FALSE(zone.contains("color")) << "пустое поле убирает ключ";
}

// Картинка кнопки проверяется так же, как картинки экрана: путь из `sprites/` или `remotes/`
// и существующий файл. Опечатка не должна молча попадать в профиль.
TEST_F(ContentFieldsTest, ButtonPictureMustExistInTheResources) {
    open(QJsonObject{{"textSize", 14}}, {});
    auto* picture = dialog->findChild<QLineEdit*>("screenTileImage");
    ASSERT_NE(picture, nullptr) << "нет поля картинки плитки";

    picture->setText("sprites/no_such_tile.png");
    ASSERT_TRUE(QMetaObject::invokeMethod(picture, "editingFinished", Qt::DirectConnection));
    auto zone = savedScreen().value("cell").toObject();
    EXPECT_FALSE(zone.contains("image")) << "несуществующая картинка не пишется";

    picture->setText("sprites/tile_900.png");
    ASSERT_TRUE(QMetaObject::invokeMethod(picture, "editingFinished", Qt::DirectConnection));
    zone = savedScreen().value("cell").toObject();
    EXPECT_EQ(zone.value("image").toString(), "sprites/tile_900.png");
}

// UI7: группа «Плитки» уровня «Экраны» пишет в `screens[].cell`, значение экрана главнее
// пульта и не трогает `tiles`. «Сбросить» убирает ключ экрана — значение падает на пульт.
TEST_F(ContentFieldsTest, ScreenTileStyleOverridesTheRemoteAndLeavesTilesAlone) {
    open({}, QJsonObject{{"color", "#aabbcc"}});
    auto* tabs = dialog->findChild<QTabWidget*>("zoneTabs");
    ASSERT_NE(tabs, nullptr);
    tabs->setCurrentIndex(1); // «Экраны»
    QApplication::processEvents();

    // Превью живое: снимок до правки и после (сравнивает владелец, HARMONY_ZONE_PREVIEW_DIR).
    const auto preview = qEnvironmentVariable("HARMONY_ZONE_PREVIEW_DIR");
    if (!preview.isEmpty()) {
        ASSERT_TRUE(QDir().mkpath(preview));
        ASSERT_TRUE(dialog->grab().save(preview + "/tile-screen-before.png"));
    }

    auto* fill = dialog->findChild<QLineEdit*>("screenTileColor");
    ASSERT_NE(fill, nullptr) << "нет поля заливки плиток экрана";
    fill->setText("#112233");
    ASSERT_TRUE(QMetaObject::invokeMethod(fill, "editingFinished", Qt::DirectConnection));

    EXPECT_EQ(savedScreen().value("cell").toObject().value("color").toString(), "#112233")
        << "поле экрана пишет в screens[].cell";
    EXPECT_EQ(savedProfile().value("tiles").toObject().value("color").toString(), "#aabbcc")
        << "поле экрана не трогает tiles пульта";
    EXPECT_EQ(sourceOf("screenTileColorSource"), "screen") << "у ячейки нет своего цвета — берёт с экрана";

    if (!preview.isEmpty()) {
        QApplication::processEvents();
        ASSERT_TRUE(dialog->grab().save(preview + "/tile-screen-after.png"));
    }

    auto* reset = dialog->findChild<QToolButton*>("screenTileColorReset");
    ASSERT_NE(reset, nullptr);
    ASSERT_TRUE(QMetaObject::invokeMethod(reset, "clicked", Qt::DirectConnection));
    EXPECT_FALSE(savedScreen().value("cell").toObject().contains("color"))
        << "«Сбросить» убирает ключ с экрана";
    EXPECT_EQ(sourceOf("screenTileColorSource"), "tiles") << "значение снова берётся с пульта";
}

// UI7: группа «Плитки» уровня «Пульт» пишет в `tiles` и не трогает экран; `imageFit` —
// слово из списка значений.
TEST_F(ContentFieldsTest, RemoteTileStyleGoesToTheTilesLevel) {
    open({}, {});
    auto* tabs = dialog->findChild<QTabWidget*>("zoneTabs");
    ASSERT_NE(tabs, nullptr);
    tabs->setCurrentIndex(3); // «Параметры»
    QApplication::processEvents();

    auto* fill = dialog->findChild<QLineEdit*>("remoteTileColor");
    ASSERT_NE(fill, nullptr) << "нет поля заливки плиток пульта";
    fill->setText("#445566");
    ASSERT_TRUE(QMetaObject::invokeMethod(fill, "editingFinished", Qt::DirectConnection));
    EXPECT_EQ(savedProfile().value("tiles").toObject().value("color").toString(), "#445566")
        << "поле пульта пишет в tiles";
    EXPECT_FALSE(savedScreen().value("cell").toObject().contains("color"))
        << "поле пульта не трогает экран";
    EXPECT_EQ(sourceOf("screenTileColorSource"), "tiles") << "значение ячейки теперь с пульта";

    auto* picture = dialog->findChild<QLineEdit*>("remoteTileImage");
    ASSERT_NE(picture, nullptr) << "нет поля картинки плиток пульта";
    picture->setText("sprites/tile_900.png");
    ASSERT_TRUE(QMetaObject::invokeMethod(picture, "editingFinished", Qt::DirectConnection));
    EXPECT_EQ(savedProfile().value("tiles").toObject().value("image").toString(), "sprites/tile_900.png")
        << "картинка пульта пишется в tiles.image";

    choose("remoteTileFit", "cover");
    EXPECT_EQ(savedProfile().value("tiles").toObject().value("imageFit").toString(), "cover");

    auto* reset = dialog->findChild<QToolButton*>("remoteTileColorReset");
    ASSERT_NE(reset, nullptr);
    ASSERT_TRUE(QMetaObject::invokeMethod(reset, "clicked", Qt::DirectConnection));
    EXPECT_FALSE(savedProfile().value("tiles").toObject().contains("color"))
        << "«Сбросить» убирает ключ с уровня пульта";
    EXPECT_EQ(sourceOf("screenTileColorSource"), "") << "без значения на уровнях — встроенный дефолт";
}

TEST_F(ContentFieldsTest, TileHasNoIndividualAppearanceEditors) {
    open(QJsonObject{{"color", "#112233"}, {"textColor", "#445566"}}, QJsonObject{{"color", "#aabbcc"}});
    EXPECT_EQ(sourceOf("screenTileColorSource"), "screen");
    EXPECT_EQ(sourceOf("remoteTileColorSource"), "tiles");
    EXPECT_EQ(dialog->findChild<QLineEdit*>("zoneColor"), nullptr);
    EXPECT_EQ(dialog->findChild<QComboBox*>("zoneContent"), nullptr);
    EXPECT_EQ(dialog->findChild<QLineEdit*>("zoneCellImage"), nullptr);
}

// Владелец 29.11: свойства сгруппированы. Владелец 08.12: заголовок «Свойства · имя» убран
// (имя и тип видны в списке зон), группы «Кнопка» и «Положение и размер» всегда раскрыты.
TEST_F(ContentFieldsTest, PropertiesAreGroupedAndFollowTheClickedButton) {
    open({}, {});
    openScreensTab(*dialog); // группы стилей ячейки — на вкладке «Экраны», раздел «Ячейка»
    openCellSection(*dialog);
    expandAccordionGroups(dialog); // видимость групп проверяется ниже: группы развёрнуты
    for (const char* name : {"zoneButtonGroup", "zoneGeometryGroup", "zoneColoursGroup", "zoneContentGroup"}) {
        EXPECT_NE(dialog->findChild<QGroupBox*>(name), nullptr) << name;
    }
    EXPECT_EQ(dialog->findChild<QLabel*>("zonePropertiesTitle"), nullptr)
        << "заголовок «Свойства» с дублем имени убран (решение владельца 08.12.2026)";
    auto* buttonGroup = qobject_cast<harmony::app::zoneEditorDetail::AccordionGroup*>(
        dialog->findChild<QGroupBox*>(QStringLiteral("zoneButtonGroup")));
    ASSERT_NE(buttonGroup, nullptr);
    EXPECT_TRUE(buttonGroup->isExpanded()) << "группа «Кнопка» раскрыта сразу, без заголовка";

    selectZone("ScreenSlot", "slot1");
    auto* colours = dialog->findChild<QGroupBox*>("zoneColoursGroup");
    ASSERT_NE(colours, nullptr);
    EXPECT_FALSE(colours->isVisible()) << "оформление плиток только на уровне экрана и пульта";

    selectZone("ScreenLabel", "Title");
    EXPECT_FALSE(colours->isVisible()) << "у подписи нет заливки и рамки";
}

// UI3: группа «Содержимое ячейки» не висит пустой — без видимых полей она скрыта,
// а на слое «Корпус» полей содержимого нет вовсе.
TEST_F(ContentFieldsTest, ContentGroupHidesWhenNoFieldIsVisible) {
    open({}, {});
    openScreensTab(*dialog); // группа содержимого — на вкладке «Экраны», раздел «Ячейка»
    openCellSection(*dialog);
    expandAccordionGroups(dialog); // видимость группы проверяется ниже: группы развёрнуты
    auto* group = dialog->findChild<QGroupBox*>("zoneContentGroup");
    ASSERT_NE(group, nullptr);
    EXPECT_FALSE(group->isVisible());
    selectZone("ScreenLabel", "Title");
    EXPECT_TRUE(group->isVisible());

    auto* layer = dialog->findChild<QComboBox*>("zoneLayer");
    ASSERT_NE(layer, nullptr);
    ASSERT_GT(layer->count(), 1) << "в тестовой модели должен быть и корпус, и экран";
    layer->setCurrentIndex(0); // «Корпус»: hardware.zones
    QApplication::processEvents();
    EXPECT_FALSE(group->isVisible()) << "на слое «Корпус» группа содержимого скрыта";
}

// Вариант A (08.12.2026): на вкладке «Экраны» открыт один раздел; вид плиток — общий пульта или
// свой у экрана (как зона плиток): показаны поля того уровня, который выбран флажком.
TEST_F(ContentFieldsTest, ScreensTabShowsOneSectionAndTheTileLookScope) {
    open({}, {});
    openScreensTab(*dialog);
    const auto page = [this](int index) {
        return dialog->findChild<QWidget*>(QStringLiteral("zoneSectionPage%1").arg(index));
    };
    for (int i = 0; i < 5; ++i) ASSERT_NE(page(i), nullptr) << "нет страницы раздела " << i;
    EXPECT_TRUE(page(0)->isVisible()) << "сначала открыт «Макет»";
    EXPECT_FALSE(page(1)->isVisible());

    auto* tilesButton = dialog->findChild<QPushButton*>("zoneSection3");
    ASSERT_NE(tilesButton, nullptr);
    tilesButton->click();
    QApplication::processEvents();
    EXPECT_TRUE(page(3)->isVisible());
    EXPECT_FALSE(page(0)->isVisible()) << "открыт один раздел";

    auto* own = dialog->findChild<QCheckBox*>("zoneOwnTiles");
    auto* screenTiles = dialog->findChild<QGroupBox*>("zoneTilesGroup");
    auto* remoteTiles = dialog->findChild<QGroupBox*>("zoneRemoteTilesGroup");
    ASSERT_NE(own, nullptr);
    ASSERT_NE(screenTiles, nullptr);
    ASSERT_NE(remoteTiles, nullptr);
    EXPECT_FALSE(own->isChecked()) << "у экрана нет своих ключей вида плиток";
    EXPECT_TRUE(remoteTiles->isVisible()) << "правятся общие плитки пульта";
    EXPECT_FALSE(screenTiles->isVisible());
    own->setChecked(true);
    QApplication::processEvents();
    EXPECT_TRUE(screenTiles->isVisible()) << "свой вид: поля экрана";
    EXPECT_FALSE(remoteTiles->isVisible());
}

// UI4, тест на сохранность файла: повторный выбор типа для зон корпуса 900 в списке «Вид»
// не меняет ни одной пары `id` → `kind` (правило Р3а не перепишет данные исправного профиля).
TEST(ZoneEditorDialog, ReSelectingBodyTypesKeepsTheFileKinds) {
    WorkingProfile state("900");
    const auto restore = qScopeGuard([&] { state.restore(); });
    ASSERT_TRUE(state.installBundled());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());

    const auto original =
        QJsonDocument::fromJson(state.builtin()).object().value("hardware").toObject().value("zones").toArray();
    ASSERT_FALSE(original.isEmpty());

    harmony::app::ZoneEditorDialog dialog("900");
    dialog.show();
    QApplication::processEvents();
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* kinds = dialog.findChild<QComboBox*>("zoneKind");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(kinds, nullptr);

    for (int i = 0; i < canvas->zones().size(); ++i) {
        const auto zone = canvas->zones()[i].toObject();
        const auto type = harmony::app::zoneEditing::typeOf(zone.value("kind").toString());
        ASSERT_TRUE(type) << "неожиданный вид зоны " << zone.value("id").toString().toStdString();
        canvas->setSelection({i});
        QApplication::processEvents(); // поля properties обновились: idEdit_ и kindBox_ про эту зону
        const int index = kinds->findData(harmony::app::zoneEditing::bodyTypeData(*type));
        ASSERT_GE(index, 0) << "в списке «Вид» нет типа зоны " << zone.value("id").toString().toStdString();
        // Сначала чужой тип, потом свой: applyKind срабатывает на каждой зоне, и последний
        // выбор — тип самой зоны; правило Р3а обязан вернуть вид файла.
        kinds->setCurrentIndex((index + 1) % 3);
        QApplication::processEvents();
        kinds->setCurrentIndex(index);
        QApplication::processEvents();
    }

    auto* save = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(save, nullptr);
    save->click();

    QFile file(state.modern);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto after =
        QJsonDocument::fromJson(file.readAll()).object().value("hardware").toObject().value("zones").toArray();
    QHash<QString, QString> beforePairs, afterPairs;
    const auto collect = [](const QJsonArray& zones, QHash<QString, QString>& out) {
        for (const auto& value : zones) {
            const auto zone = value.toObject();
            out.insert(zone.value("id").toString(), zone.value("kind").toString());
        }
    };
    collect(original, beforePairs);
    collect(after, afterPairs);
    EXPECT_EQ(afterPairs, beforePairs) << "повторный выбор типа изменил вид какой-то зоны";
}

// UI5: вкладка «Экраны» разбита на группы; ни одно прежнее поле не потеряно, группы включены
// на экране и отключены на корпусе; роль экрана правится только у черновика.
TEST(ZoneEditorDialog, ScreensTabGroupsHoldEveryField) {
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    const auto preview = qEnvironmentVariable("HARMONY_ZONE_PREVIEW_DIR");
    if (!preview.isEmpty()) harmony::app::i18n::install(*qobject_cast<QApplication*>(qApp), "ru");

    for (const QString& model : {QStringLiteral("900"), QStringLiteral("1100")}) {
        harmony::app::ZoneEditorDialog dialog(model);
        dialog.show();
        QApplication::processEvents();
        auto* tabs = dialog.findChild<QTabWidget*>("zoneTabs");
        auto* layer = dialog.findChild<QComboBox*>("zoneLayer");
        ASSERT_NE(tabs, nullptr);
        ASSERT_NE(layer, nullptr);
        ASSERT_GT(layer->count(), 1) << "у модели " << model.toStdString() << " нет экранов";
        tabs->setCurrentIndex(1); // «Экраны»
        layer->setCurrentIndex(1);
        QApplication::processEvents();

        // Все поля прежней формы — по objectName; ни одно не потеряно (список из UI5).
        // `zoneScreenCellImage` заменён на `screenTileImage` (группа «Плитки» экрана, UI7).
        for (const char* name : {"zoneScreenRole", "zoneColumns", "zoneRows", "zoneGap", "zoneOwnArea",
                                 "zoneCenterLastRow", "screenTileColor", "screenTileBorder", "screenTileTextColor",
                                 "screenTileImage", "screenTileFit", "zoneBackgroundColor",
                                 "zoneBackgroundImage", "zonePanelColor", "zoneHeaderHeight", "zoneHeaderColor",
                                 "zoneHeaderImage", "zoneFooterHeight", "zoneFooterColor", "zoneFooterImage",
                                 "zonePanelText", "zoneServiceTitle", "zoneServicePage", "zoneServiceClock",
                                 "zoneServiceBattery"}) {
            ASSERT_NE(dialog.findChild<QWidget*>(QLatin1String(name)), nullptr)
                << model.toStdString() << ": пропало поле " << name;
        }

        // Группы на месте; на экране включены, кроме «Экрана» они все включены; роль — только черновик.
        // «Служебные надписи» — здесь же, по-экранно (решение владельца 08.12.2026, уточнение 08.12):
        // флажки в заголовке группы, поля положения — открытого экрана.
        const QList<const char*> groupNames{"zoneScreenGroup", "zoneTilesAreaGroup", "zoneTilesGroup",
                                            "zoneBackgroundGroup", "zoneHeaderGroup", "zoneFooterGroup",
                                            "zoneServiceGroup"};
        for (const char* name : groupNames) {
            auto* group = dialog.findChild<QGroupBox*>(QLatin1String(name));
            ASSERT_NE(group, nullptr) << model.toStdString() << ": нет группы " << name;
            EXPECT_TRUE(group->isEnabled()) << model.toStdString() << ": группа " << name << " выключена на экране";
        }
        auto* role = dialog.findChild<QComboBox*>("zoneScreenRole");
        ASSERT_NE(role, nullptr);
        EXPECT_FALSE(role->isEnabled()) << "тип существующего экрана не должен быть редактируемым";

        if (!preview.isEmpty()) {
            ASSERT_TRUE(QDir().mkpath(preview));
            ASSERT_TRUE(dialog.grab().save(preview + QString("/screens-%1.png").arg(model)));
        }

        // На корпусе группы настроек экрана выключены; группа «Экрана» остаётся включённой.
        layer->setCurrentIndex(0);
        QApplication::processEvents();
        for (const char* name : groupNames.mid(1)) {
            auto* group = dialog.findChild<QGroupBox*>(QLatin1String(name));
            EXPECT_FALSE(group->isEnabled()) << model.toStdString() << ": группа " << name << " включена на корпусе";
        }
        EXPECT_TRUE(dialog.findChild<QGroupBox*>("zoneScreenGroup")->isEnabled());
        EXPECT_FALSE(role->isEnabled());
    }
    if (!preview.isEmpty()) harmony::app::i18n::install(*qobject_cast<QApplication*>(qApp), "en");
}

// Решение владельца 29.11: шапка и подвал, как фон и плитка, задаются цветом или спрайтом.
// UI6: поля пишутся только при поставленном флажке «своя шапка/подвал» и в `screen.regions.<зона>`.
TEST_F(ContentFieldsTest, HeaderAndFooterPicturesAreWrittenToTheScreen) {
    open({}, {});
    auto* ownHeader = dialog->findChild<QCheckBox*>("zoneOwnHeader");
    auto* ownFooter = dialog->findChild<QCheckBox*>("zoneOwnFooter");
    auto* headerHeight = dialog->findChild<QDoubleSpinBox*>("zoneHeaderHeight");
    auto* footerHeight = dialog->findChild<QDoubleSpinBox*>("zoneFooterHeight");
    auto* headerPicture = dialog->findChild<QLineEdit*>("zoneHeaderImage");
    auto* footerPicture = dialog->findChild<QLineEdit*>("zoneFooterImage");
    ASSERT_NE(ownHeader, nullptr);
    ASSERT_NE(ownFooter, nullptr);
    ASSERT_NE(headerHeight, nullptr);
    ASSERT_NE(footerHeight, nullptr);
    ASSERT_NE(headerPicture, nullptr) << "нет поля картинки шапки";
    ASSERT_NE(footerPicture, nullptr) << "нет поля картинки подвала";

    // До первой записи у экрана нет ни `regions`, ни v1-полос: флажки сняты, поля выключены
    // и скрыты (решение владельца 08.12.2026: поля видны только при поставленном флажке).
    EXPECT_FALSE(ownHeader->isChecked());
    EXPECT_FALSE(headerHeight->isEnabled());
    EXPECT_TRUE(headerHeight->isHidden()) << "поля своей шапки скрыты без флажка";
    ownHeader->setChecked(true);
    ownFooter->setChecked(true);
    EXPECT_TRUE(headerHeight->isEnabled()) << "постановка флажка включает поля группы";
    EXPECT_FALSE(headerHeight->isHidden()) << "постановка флажка показывает поля группы";

    headerHeight->setValue(20);
    ASSERT_TRUE(QMetaObject::invokeMethod(headerHeight, "editingFinished", Qt::DirectConnection));
    headerPicture->setText("sprites/head_900.png");
    ASSERT_TRUE(QMetaObject::invokeMethod(headerPicture, "editingFinished", Qt::DirectConnection));
    footerHeight->setValue(12);
    ASSERT_TRUE(QMetaObject::invokeMethod(footerHeight, "editingFinished", Qt::DirectConnection));
    footerPicture->setText("sprites/foot_900.png");
    ASSERT_TRUE(QMetaObject::invokeMethod(footerPicture, "editingFinished", Qt::DirectConnection));

    const auto regions = savedScreen().value("regions").toObject();
    EXPECT_EQ(regions.value("header").toObject().value("image").toString(), "sprites/head_900.png");
    EXPECT_EQ(regions.value("footer").toObject().value("image").toString(), "sprites/foot_900.png");
    EXPECT_EQ(regions.value("header").toObject().value("height").toDouble(), 20.0);
    EXPECT_EQ(regions.value("footer").toObject().value("height").toDouble(), 12.0);
}

// ── UI6: общие и свои шапка/подвал ────────────────────────────────────────────

namespace {
/// Записать файл (создавая каталог) — общий помощник тестов RegionsBands.
void writeBandFile(const QString& path, const QByteArray& bytes) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    ASSERT_EQ(file.write(bytes), bytes.size());
    file.close();
}
} // namespace

// UI6 п. 2: первая запись поля переносит v1-полосу `background.<зона>` в `regions` как есть
// (без подмены `pinned`); снятие флажка убирает оба ключа экрана одной записью; отмена
// возвращает и запись, и перенос (RegionCommand хранит before/after каждого).
TEST(ZoneEditorDialog, BandFieldsMigrateTheV1ObjectAndUndoRestoresIt) {
    const QString root = harmony::app::remoteResources::folder();
    const QString model = QStringLiteral("bandfixture");
    const QString dir = QDir(root).filePath(harmony::testpaths::kRemotesDir + QLatin1Char('/') + model);
    const auto cleanup = qScopeGuard([&] {
        QDir(dir).removeRecursively();
        harmony::app::remoteResources::reload();
    });
    const QByteArray photo = harmony::app::remoteResources::data(harmony::testpaths::builtinPhoto("1100"));
    ASSERT_FALSE(photo.isEmpty());
    writeBandFile(QDir(root).filePath(harmony::testpaths::photoKey(model)), photo);
    const QSize pixels = QImage::fromData(photo).size();
    const QJsonArray units{pixels.width(), pixels.height()};
    // Экран с v1-полосами: шапка с цветом, подвал — только высота.
    const QJsonObject remote{
        {"schemaVersion", 2}, {"id", model}, {"name", "Band fixture"},
        {"display", QJsonObject{{"rect", QJsonArray{0, 0, pixels.width(), pixels.height()}}}},
        {"hardware", QJsonObject{{"image", harmony::app::remoteResources::kPhotoFile},
                                 {"size", units}, {"zones", QJsonArray{}}}},
        {"screens", QJsonArray{QJsonObject{
            {"id", "test"},
            {"ref", units},
            {"background", QJsonObject{{"header", QJsonObject{{"height", 50.0}, {"color", "#112233"}}},
                                       {"footer", QJsonObject{{"height", 24.0}}}}},
            {"cells", QJsonArray{
                QJsonObject{{"id", "slot1"}, {"kind", "ScreenSlot"}, {"rect", QJsonArray{5, 60, 40, 40}}}}},
        }},
    }};
    writeBandFile(QDir(root).filePath(harmony::testpaths::profileKey(model)), QJsonDocument(remote).toJson());
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());

    harmony::app::ZoneEditorDialog dialog(model);
    dialog.show();
    QApplication::processEvents();
    auto* layerBox = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    ASSERT_NE(layerBox, nullptr);
    ASSERT_NE(canvas, nullptr);
    int screenIndex = -1;
    for (int i = 1; i < layerBox->count() && screenIndex < 0; ++i) {
        layerBox->setCurrentIndex(i);
        QApplication::processEvents();
        for (const auto& zone : canvas->zones())
            if (zone.toObject().value("kind").toString() == QLatin1String("ScreenSlot")) {
                screenIndex = i;
                break;
            }
    }
    ASSERT_GE(screenIndex, 1) << "экран с полосами не показан в списке слоёв";

    auto* ownHeader = dialog.findChild<QCheckBox*>("zoneOwnHeader");
    auto* headerHeight = dialog.findChild<QDoubleSpinBox*>("zoneHeaderHeight");
    ASSERT_NE(ownHeader, nullptr);
    ASSERT_NE(headerHeight, nullptr);
    // Флажок снят, поля выключены; значение поля — каскад с v1-полосы экрана.
    EXPECT_FALSE(ownHeader->isChecked());
    ownHeader->setChecked(true);
    EXPECT_TRUE(headerHeight->isEnabled()) << "постановка флажка включает поля группы";
    EXPECT_DOUBLE_EQ(headerHeight->value(), 50.0) << "поле показывает высоту v1-полосы";

    const auto readScreen = [&] {
        QFile file(QDir(root).filePath(harmony::testpaths::profileKey(model)));
        if (!file.open(QIODevice::ReadOnly)) return QJsonObject();
        const auto screens = QJsonDocument::fromJson(file.readAll()).object().value("screens").toArray();
        return screens.isEmpty() ? QJsonObject() : screens.first().toObject();
    };

    // Первая запись поля отложена: файл не тронут до «Сохранить изменения» (иначе
    // «Отмена» не вернула бы всё как было).
    headerHeight->setValue(60);
    ASSERT_TRUE(QMetaObject::invokeMethod(headerHeight, "editingFinished", Qt::DirectConnection));
    EXPECT_FALSE(readScreen().value("regions").toObject().contains("header"))
        << "правка поля записана в файл до сохранения";

    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(saveButton, nullptr);
    const auto flush = [&] {
        saveButton->click();
        QApplication::processEvents();
    };

    // «Сохранить»: объект полосы перенесён в `regions` как есть, правка легла в перенесённый.
    flush();
    auto screen = readScreen();
    const auto regions = screen.value("regions").toObject();
    EXPECT_EQ(regions.value("header").toObject().value("height").toDouble(), 60.0);
    EXPECT_EQ(regions.value("header").toObject().value("color").toString(), "#112233");
    EXPECT_FALSE(regions.value("header").toObject().contains("pinned")) << "перенос не подменяет `pinned`";
    EXPECT_FALSE(screen.value("background").toObject().contains("header"));
    // Сохранение наводит единую схему (UI6 п. 4): v1-полоса подвала уходит в `regions`;
    // высота та же — правка шапки её не тронула.
    EXPECT_EQ(regions.value("footer").toObject().value("height").toDouble(), 24.0)
        << "правка шапки не тронула v1-полосу подвала";

    // Снятие флажка убирает оба ключа экрана одной записью.
    ownHeader->setChecked(false);
    EXPECT_FALSE(ownHeader->isChecked());
    flush();
    screen = readScreen();
    EXPECT_FALSE(screen.value("regions").toObject().contains("header"));
    EXPECT_FALSE(screen.value("background").toObject().contains("header"));

    // Отмены: первая возвращает запись (черновик снова с регионом экрана), вторая —
    // перенос (v1-полоса экрана восстановлена как была). Файл отмены не переписывают:
    // в нём остаётся последняя сохранённая запись.
    QAction* undoAction = nullptr;
    for (QAction* action : dialog.findChildren<QAction*>())
        if (action->text() == QLatin1String("Undo")) undoAction = action;
    ASSERT_NE(undoAction, nullptr);
    undoAction->trigger();
    QApplication::processEvents();
    EXPECT_TRUE(saveButton->isEnabled()) << "первая отмена вернула запись поля: правка снова есть";
    undoAction->trigger();
    QApplication::processEvents();
    // Черновик восстановлен: флажок снова включает поля — и показывает высоту v1-полосы.
    ownHeader->setChecked(true);
    EXPECT_TRUE(headerHeight->isEnabled());
    EXPECT_DOUBLE_EQ(headerHeight->value(), 50.0) << "вторая отмена не вернула v1-полосу";
    // Файл не переписывался отменами: Regions и v1-полоса — как после последнего сохранения.
    screen = readScreen();
    EXPECT_FALSE(screen.value("background").toObject().contains("header"))
        << "отмена переписала файл: v1-полоса вернулась на диск";
}

// UI6 п. 4: сохранение редактора наводит единую схему (правило C5, см. remoteSchemaTest):
// v1-полосы всех экранов переходят в `regions`, одинаковые поднимаются в `display.regions`,
// разные остаются у экранов.
TEST(ZoneEditorDialog, SaveMovesCommonV1BandsToTheRemote) {
    const QString root = harmony::app::remoteResources::folder();
    const QString model = QStringLiteral("bandhoist");
    const QString dir = QDir(root).filePath(harmony::testpaths::kRemotesDir + QLatin1Char('/') + model);
    const auto cleanup = qScopeGuard([&] {
        QDir(dir).removeRecursively();
        harmony::app::remoteResources::reload();
    });
    const QByteArray photo = harmony::app::remoteResources::data(harmony::testpaths::builtinPhoto("1100"));
    ASSERT_FALSE(photo.isEmpty());
    writeBandFile(QDir(root).filePath(harmony::testpaths::photoKey(model)), photo);
    const QSize pixels = QImage::fromData(photo).size();
    const QJsonArray units{pixels.width(), pixels.height()};
    const QJsonObject header{{"height", 50.0}, {"color", "#112233"}};
    auto screen = [&](const QString& id, qreal footerHeight) {
        return QJsonObject{
            {"id", id},
            {"ref", units},
            {"background", QJsonObject{{"header", header}, {"footer", QJsonObject{{"height", footerHeight}}}}},
            {"cells", QJsonArray{
                QJsonObject{{"id", "slot1"}, {"kind", "ScreenSlot"}, {"rect", QJsonArray{5, 60, 40, 40}}}}},
        };
    };
    const QJsonObject remote{
        {"schemaVersion", 2}, {"id", model}, {"name", "Band hoist"},
        {"display", QJsonObject{{"rect", QJsonArray{0, 0, pixels.width(), pixels.height()}}}},
        {"hardware", QJsonObject{{"image", harmony::app::remoteResources::kPhotoFile},
                                 {"size", units}, {"zones", QJsonArray{}}}},
        {"screens", QJsonArray{screen(QStringLiteral("test"), 24.0), screen(QStringLiteral("test2"), 30.0)}},
    };
    writeBandFile(QDir(root).filePath(harmony::testpaths::profileKey(model)), QJsonDocument(remote).toJson());
    ASSERT_TRUE(harmony::testpaths::startup().isEmpty());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());

    harmony::app::ZoneEditorDialog dialog(model);
    dialog.show();
    QApplication::processEvents();
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(saveButton, nullptr);

    // Любая правка делает файл «грязным» — сохранение тогда выполняется и наведение вместе с ней.
    canvas->resize(800, 600);
    canvas->fitView();
    const QRectF layerRect = canvas->visibleLayerRect();
    const QPoint empty = canvas->rect().center();
    ASSERT_TRUE(layerRect.contains(QPointF(empty))) << "центр холста вне слоя";
    canvas->setDrawMode(true);
    const auto send = [canvas](QEvent::Type type, const QPoint& pos, Qt::MouseButton button, Qt::MouseButtons buttons) {
        QMouseEvent event(type, pos, pos, button, buttons, Qt::NoModifier);
        QApplication::sendEvent(canvas, &event);
    };
    send(QEvent::MouseButtonPress, empty, Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseMove, empty + QPoint(40, 30), Qt::LeftButton, Qt::LeftButton);
    send(QEvent::MouseButtonRelease, empty + QPoint(40, 30), Qt::LeftButton, Qt::NoButton);
    ASSERT_EQ(canvas->zones().size(), 1) << "зона не нарисована";
    saveButton->click();

    QFile file(QDir(root).filePath(harmony::testpaths::profileKey(model)));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto saved = QJsonDocument::fromJson(file.readAll()).object();
    const auto displayRegions = saved.value("display").toObject().value("regions").toObject();
    // Одинаковая шапка обоих экранов поднята в `display.regions`; у шапки проставлен `pinned`.
    EXPECT_EQ(displayRegions.value("header").toObject().value("height").toDouble(), 50.0);
    EXPECT_EQ(displayRegions.value("header").toObject().value("color").toString(), "#112233");
    EXPECT_TRUE(displayRegions.value("header").toObject().value("pinned").toBool());
    // Разные подвалы не поднимались: остались регионами своих экранов.
    EXPECT_FALSE(displayRegions.contains("footer"));
    for (const auto& value : saved.value("screens").toArray()) {
        const auto s = value.toObject();
        EXPECT_FALSE(s.value("background").toObject().contains("header")) << "v1-полоса шапки не ушла в regions";
        EXPECT_FALSE(s.value("regions").toObject().contains("header"));
        EXPECT_TRUE(s.value("regions").toObject().contains("footer")) << "подвал экрана потерян";
    }
}

// UI6c: перетаскивание линии холста пишет высоту на том уровне, где регион задан:
// флажок снят — в общий `display.regions`, поставлен — в `screen.regions`; одно перетаскивание —
// одна отмена; граница не выходит за экран (шапка и подвал вместе оставляют телу единицу).
TEST(ZoneEditorDialog, CanvasBandDragWritesTheLevelTheCheckboxChooses) {
    WorkingProfile state(QStringLiteral("900"));
    ASSERT_TRUE(state.installBundled());
    ASSERT_TRUE(harmony::app::remoteResources::reload().isEmpty());
    const auto cleanup = qScopeGuard([&] { state.restore(); });

    const auto readProfile = [&] {
        QFile file(state.modern);
        if (!file.open(QIODevice::ReadOnly)) return QJsonObject();
        return QJsonDocument::fromJson(file.readAll()).object();
    };
    const auto baseline = readProfile();
    const auto baseRegions = baseline.value("display").toObject().value("regions").toObject();
    const qreal baseHeader = baseRegions.value("header").toObject().value("height").toDouble();
    const qreal footerHeight = baseRegions.value("footer").toObject().value("height").toDouble();
    const auto ref = baseline.value("screens").toArray().first().toObject().value("ref").toArray();
    ASSERT_EQ(ref.size(), 2);
    const qreal screenH = ref[1].toDouble();
    const QString screenId = baseline.value("screens").toArray().first().toObject().value("id").toString();
    ASSERT_GT(baseHeader, 0);
    ASSERT_GT(footerHeight, 0);
    ASSERT_FALSE(screenId.isEmpty());

    harmony::app::ZoneEditorDialog dialog(QStringLiteral("900"));
    dialog.show();
    QApplication::processEvents();
    auto* layerBox = dialog.findChild<QComboBox*>("zoneLayer");
    auto* canvas = dialog.findChild<harmony::app::ZoneCanvas*>();
    auto* ownHeader = dialog.findChild<QCheckBox*>("zoneOwnHeader");
    ASSERT_NE(layerBox, nullptr);
    ASSERT_NE(canvas, nullptr);
    ASSERT_NE(ownHeader, nullptr);
    layerBox->setCurrentIndex(1); // первый экран файла
    QApplication::processEvents();

    QAction* undoAction = nullptr;
    for (QAction* action : dialog.findChildren<QAction*>())
        if (action->text() == QLatin1String("Undo")) undoAction = action;
    ASSERT_NE(undoAction, nullptr);

    // Линию шапки тянут до самого низа холста: граница обязана упереться в ограничение.
    const auto dragHeaderDown = [&] {
        canvas->resize(800, 600);
        canvas->fitView();
        QApplication::processEvents();
        const auto send = [canvas](QEvent::Type type, const QPoint& pos, Qt::MouseButton button,
                                   Qt::MouseButtons buttons) {
            QMouseEvent event(type, pos, pos, button, buttons, Qt::NoModifier);
            QApplication::sendEvent(canvas, &event);
        };
        const int x = canvas->width() / 2;
        const QPoint press(x, qRound(canvas->bandLineY(1)));
        const QPoint end(x, canvas->height() - 1);
        send(QEvent::MouseButtonPress, press, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, end, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
        QApplication::processEvents();
    };
    const auto savedScreen = [&] {
        for (const auto& value : readProfile().value("screens").toArray())
            if (value.toObject().value("id").toString() == screenId) return value.toObject();
        return QJsonObject();
    };
    const qreal cap = screenH - footerHeight - 1;

    auto* saveButton = dialog.findChild<QPushButton*>("zoneSave");
    ASSERT_NE(saveButton, nullptr);
    const auto flush = [&] {
        saveButton->click();
        QApplication::processEvents();
    };
    const auto remoteHeaderHeight = [&] {
        return readProfile().value("display").toObject().value("regions").toObject()
            .value("header").toObject().value("height").toDouble();
    };

    // Флажок снят: перетаскивание — отложенная правка, файл не тронут до «Сохранить изменения».
    EXPECT_FALSE(ownHeader->isChecked());
    dragHeaderDown();
    EXPECT_EQ(remoteHeaderHeight(), baseHeader) << "правка поля записана в файл до сохранения";
    EXPECT_TRUE(saveButton->isEnabled()) << "правка не сделала модель «грязной»";

    // Отмена убирает правку: сохранять нечего, файл нетронут.
    undoAction->trigger();
    QApplication::processEvents();
    EXPECT_FALSE(saveButton->isEnabled()) << "после отмены правки остались";
    EXPECT_EQ(remoteHeaderHeight(), baseHeader);

    // Флажок поставлен: перетаскивание правит регион экрана — тоже отложенно, файл не тронут.
    // Линию тянут до сохранения: после записи общий регион уже у низа холста, и
    // перетаскивание ничего бы не меняло.
    ownHeader->setChecked(true);
    dragHeaderDown();
    EXPECT_EQ(remoteHeaderHeight(), baseHeader) << "перетаскивание на экране тронуло общий регион";
    EXPECT_FALSE(savedScreen().value("regions").toObject().contains("header"))
        << "правка экрана записана в файл до сохранения";
    EXPECT_TRUE(saveButton->isEnabled()) << "правка экрана не сделала модель «грязной»";
    undoAction->trigger();
    QApplication::processEvents();
    EXPECT_FALSE(saveButton->isEnabled()) << "отмена не убрала правку экрана";

    // Флажок снят: перетаскивание и «Сохранить изменения» — общий регион пульта записан.
    ownHeader->setChecked(false);
    dragHeaderDown();
    flush();
    EXPECT_EQ(remoteHeaderHeight(), cap) << "перетаскивание не двинуло display.regions.header.height";
    EXPECT_FALSE(savedScreen().value("regions").toObject().contains("header"))
        << "перетаскивание со снятым флажок записало регион экрана";
}


// Временный визуальный снапшот (диагностика 08.12): низ вкладки «Экраны» — перенесённые
