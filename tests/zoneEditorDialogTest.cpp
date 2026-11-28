#include "../app/src/widgets/zoneEditorDialog.h"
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
#include <QProcess>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QScopeGuard>
#include <QToolButton>
#include <QMouseEvent>
#include <QUndoStack>
#include <QTemporaryDir>
#include <QDir>
#include <QImage>
#include <utility>
#include <gtest/gtest.h>

namespace {
/// Профиль модели в рабочей папке рядом с exe. Снимок обоих имён: после V0 каталог,
/// оставшийся от прошлой версии, может содержать только старое `remote.json`.
struct WorkingProfile {
    QString model;
    QString modern, legacy, backup;
    QByteArray modernBytes, legacyBytes;

    explicit WorkingProfile(const QString& id) : model(id) {
        const QString root = harmony::app::remoteResources::folder();
        using namespace harmony::testpaths;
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
    QTemporaryDir resources;
    ASSERT_TRUE(harmony::app::remoteResources::reload(resources.path()).isEmpty());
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
    QTemporaryDir resources;
    ASSERT_TRUE(harmony::app::remoteResources::reload(resources.path()).isEmpty());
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

TEST(ZoneEditorDialog, RemoteFieldsAreWrittenToFileRightAway) {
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
    ASSERT_NE(touch, nullptr);
    ASSERT_NE(driver, nullptr);
    // W3: список формата убран (его никто не читает: формат определяется данными файла и
    // семейством каталога); список связи остался — без поля в файле показывает значение
    // каталога, с полем показывает значение файла и он приоритетнее.
    EXPECT_EQ(driver->currentData().toString(), "usb-hid");
    EXPECT_EQ(dialog.findChild<QComboBox*>("zoneFormat"), nullptr);
    EXPECT_FALSE(touch->isChecked());
    touch->setChecked(true);
    QFile after(state.modern);
    ASSERT_TRUE(after.open(QIODevice::ReadOnly));
    const QByteArray text = after.readAll();
    const auto remote = QJsonDocument::fromJson(text).object();
    EXPECT_TRUE(remote["capabilities"].toObject().value("touch").toBool());
    // Точечная правка: изменилась одна строка, остальной файл тот же.
    QByteArray expected = original;
    expected.replace("\"touch\": false", "\"touch\": true");
    EXPECT_EQ(text, expected);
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
    touch->setChecked(true); // правка пишется сразу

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
    QTemporaryDir resources;
    ASSERT_TRUE(harmony::app::remoteResources::reload(resources.path()).isEmpty());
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
    QTemporaryDir resources;
    ASSERT_TRUE(harmony::app::remoteResources::reload(resources.path()).isEmpty());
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

TEST(ZoneEditorDialog, CommonTileAreaMovesTilesOnAllScreens) {
    QTemporaryDir resources;
    ASSERT_TRUE(harmony::app::remoteResources::reload(resources.path()).isEmpty());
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
    QTemporaryDir resources;
    ASSERT_TRUE(harmony::app::remoteResources::reload(resources.path()).isEmpty());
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
    ASSERT_NE(touch, nullptr);
    touch->setChecked(true); // поле пишется сразу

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

    /// Профиль тестовой модели: экран с одной ячейкой `ScreenSlot`, значения на уровнях
    /// `cell` экрана и `tiles`.
    void open(const QJsonObject& screenCell, const QJsonObject& tiles) {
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

        const QJsonObject remote{
            {"schemaVersion", 2},
            {"id", "contentfixture"},
            {"name", "Content fixture"},
            {"display", QJsonObject{{"rect", QJsonArray{0, 0, pixels.width(), pixels.height()}}}},
            {"hardware", QJsonObject{{"image", harmony::app::remoteResources::kPhotoFile},
                                     {"size", units}, {"zones", QJsonArray{}}}},
            {"tiles", tiles},
            {"screens", QJsonArray{QJsonObject{
                {"id", "test"},
                {"ref", units},
                {"cell", screenCell},
                {"cells", QJsonArray{QJsonObject{
                    {"id", "slot1"}, {"kind", "ScreenSlot"},
                    {"rect", QJsonArray{5, 5, 40, 40}}}}}},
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

    /// Убрать тестовую модель и перечитать ресурсы: следующий тест видит чистый каталог.
    void TearDown() override {
        const QString root = harmony::app::remoteResources::folder();
        QDir(QDir(root).filePath(harmony::testpaths::kRemotesDir + QStringLiteral("/contentfixture"))).removeRecursively();
        harmony::app::remoteResources::reload();
        delete dialog;
    }
};
} // namespace

TEST_F(ContentFieldsTest, FieldWritesTheKeyToTheCellAndResetRemovesIt) {
    open({}, {});

    choose("zoneContent", "text");
    EXPECT_EQ(canvas->zones()[cell].toObject().value("content").toString(), "text")
        << "список пишет ключ в ячейку";

    choose("zoneTextLines", "1");
    EXPECT_EQ(canvas->zones()[cell].toObject().value("textLines").toInt(), 1);

    auto* reset = dialog->findChild<QToolButton*>("zoneTextLinesReset");
    ASSERT_NE(reset, nullptr);
    ASSERT_TRUE(QMetaObject::invokeMethod(reset, "clicked", Qt::DirectConnection));
    const auto after = canvas->zones()[cell].toObject();
    EXPECT_FALSE(after.contains("textLines"))
        << "«Сбросить» удаляет ключ: значение снова берётся по каскаду";
    EXPECT_EQ(after.value("content").toString(), "text") << "сброс одного поля не трогает другие";
}

TEST_F(ContentFieldsTest, FieldShowsWhereItsValueComesFrom) {
    // Значение из экрана (`cell` экрана) и из пульта (`tiles`); `content` — встроенный дефолт.
    open(QJsonObject{{"iconPosition", "left"}}, QJsonObject{{"textLines", 1}});
    EXPECT_EQ(sourceOf("zoneIconPositionSource"), "screen");
    EXPECT_EQ(sourceOf("zoneTextLinesSource"), "tiles");
    EXPECT_EQ(sourceOf("zoneContentSource"), "") << "без значения на уровнях — встроенный дефолт";

    // Значение самой ячейки идёт раньше экрана: источник меняется, когда ключ появляется в ячейке.
    choose("zoneIconPosition", "top");
    EXPECT_EQ(canvas->zones()[cell].toObject().value("iconPosition").toString(), "top");
    EXPECT_EQ(sourceOf("zoneIconPositionSource"), "cell")
        << "значение ячейки важнее значения экрана";
}
