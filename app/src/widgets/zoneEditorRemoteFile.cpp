/**
 * @file zoneEditorRemoteFile.cpp
 * @brief Редактор зон: сохранение и запись полей profile.json, вкладка «Пульт».
 */

#include "zoneEditorDialog.h"
#include "../remoteSchema.h"
#include <QSpinBox>
#include "zoneEditorShared.h"

#include "../modern/remoteView.h"
#include "../remoteResources.h"
#include "../zoneEditing.h"

#include "harmony/core/remoteCatalog.h"

#include <QCheckBox>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QScopeGuard>

#include <utility>

namespace harmony::app {

using namespace zoneEditorDetail;

// ── Сохранение ────────────────────────────────────────────────────────────────

bool ZoneEditorDialog::save() {
    if (actionPanel_->isVisible() && actionBox_->currentData() == "key" && commandBox_->currentText().trimmed().isEmpty()) {
        note(tr("Choose a button for this zone."));
        commandBox_->setFocus();
        return false;
    }
    if (!isDirty()) return true;
    // Решением владельца (02.12) файла профиля может не быть: первое сохранение создаёт его
    // по структуре заготовки, и в него пишутся зоны и правки.
    if (!ensureProfileFile()) return false;
    for (const Layer& l : layers_) {
        if (l.draft || l.current == l.original) continue;
        for (const auto& issue : issuesOf(l)) {
            if (issue.level != zoneEditing::Issue::Level::Error) continue;
            QMessageBox::warning(this, windowTitle(),
                                 tr("Layer %1 has errors, the program would reject these resources: %2").arg(l.caption, issue.text));
            return false;
        }
    }

    const QString path = remotePath();
    // V0: профиль пишется только как profile.json. Если у модели ещё старый remote.json,
    // он один раз переводится на новое имя: прежний текст остаётся в remote.json.bak.
    if (!adoptProfileFile()) return false;

    // Внешние изменения нельзя незаметно заменить целым старым массивом зон.
    QHash<QString, QByteArray> disk;
    QStringList conflicts;
    for (auto it = files_.cbegin(); it != files_.cend(); ++it) {
        QFile file(remoteResources::folder() + '/' + it.key());
        if (!file.open(QIODevice::ReadOnly)) conflicts.append(it.key());
        else {
            disk.insert(it.key(), file.readAll());
            if (disk.value(it.key()) != it.value()) conflicts.append(it.key());
        }
    }
    if (!conflicts.isEmpty()) {
        QMessageBox box(QMessageBox::Warning, windowTitle(),
            tr("These files changed outside the editor."), QMessageBox::Cancel, this);
        box.setDetailedText(conflicts.join('\n'));
        box.setInformativeText(tr("Save my edits: the editor writes only the parts it changed into the current file. Reload: discard my edits and take the file from disk."));
        auto* merge = box.addButton(tr("Save my edits on top"), QMessageBox::AcceptRole);
        auto* reload = box.addButton(tr("Reload and discard my edits"), QMessageBox::DestructiveRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == reload) reloadModel(hasLayer() ? layer().key : QString(), true);
        if (box.clickedButton() != merge) return false;
    }
    // Файл старой схемы записывается сразу в текущей: текст зон при загрузке взят из того же перевода.
    QByteArray remote = remoteResources::currentSchema(disk.value(path), model_);
    // UI6 п. 4: наведение единой схемы при сохранении — полосы v1 всех экранов переходят в
    // `regions`, одинаковые regions поднимаются в `display.regions`. Наведение трогает все
    // экраны сразу, поэтому при любых изменениях файл перезаписывается целиком; если менять
    // нечего, текст файла остаётся прежним (форматирование не трогается).
    {
        QJsonObject doc = QJsonDocument::fromJson(remote).object();
        // Оба правила выполняются всегда: перенос v1-полос возвращает true, и короткое
        // замыкание «||» пропускало бы подъём одинаковых регионов в `display.regions`.
        const bool moved = remoteSchema::moveBackgroundBands(doc);
        const bool hoisted = remoteSchema::hoistCommonRegions(doc);
        if (moved || hoisted)
            remote = QJsonDocument(doc).toJson(QJsonDocument::Indented);
    }
    const auto fail = [this](const QString& file) {
        QMessageBox::warning(this, windowTitle(), tr("Could not update %1: the file structure is not recognised.").arg(file));
        return false;
    };

    // Общая зона плиток изменилась: она пишется в tiles.area, а экраны со своей зоной получают grid.area явно.
    const auto common = commonArea(false);
    const bool commonChanged = common != commonArea(true);
    // У каждого пульта свои экраны: правка одного файла не затрагивает другие модели.
    for (const Layer& l : layers_) {
        if (l.draft || (l.current == l.original && !commonChanged)) continue;
        if (l.current.zones != l.original.zones) {
            const auto patched = zoneEditing::patchZones(remote, l.body() ? QString() : l.layout, linesOf(l));
            if (!patched) return fail(path);
            remote = *patched;
        }
        if (!l.body() && (l.current.zones != l.original.zones || l.current.gap != l.original.gap)) {
            // Сетка экрана (cols × rows, зазор) хранится в profile.json рядом с зонами и всегда им соответствует.
            const QSize grid = slotGrid(l.current.zones);
            const auto withGrid = zoneEditing::patchGrid(remote, l.layout, grid.width(), grid.height(), l.current.gap);
            if (!withGrid) return fail(path);
            remote = *withGrid;
        }
        if (!l.body() && l.current.screen &&
            (l.current.screen != l.original.screen || l.current.ownArea != l.original.ownArea || commonChanged)) {
            // Своя зона — в grid.area экрана; у экрана с общей зоной своей нет.
            const QJsonValue area = l.current.ownArea ? QJsonValue(rectArray(*l.current.screen)) : QJsonValue(QJsonValue::Undefined);
            const auto withArea = zoneEditing::patchValue(remote, l.layout, {QStringLiteral("grid"), QStringLiteral("area")}, area);
            if (!withArea) return fail(path);
            remote = *withArea;
        }
        if (l.body() && l.current.screen != l.original.screen) {
            const auto patched = zoneEditing::patchDisplay(remote, l.current.screen);
            if (!patched) return fail(path);
            remote = *patched;
        }
    }
    // Отложенные точечные правки полей («Пульт»/«Экраны»): ложатся в файл поверх зон.
    // Пути правок не пересекаются с зонами и сеткой, порядок применения не важен.
    for (const PendingEdit& edit : pending_) {
        const auto patched = zoneEditing::patchValue(remote, edit.screenId, edit.keys, edit.value);
        if (!patched) return fail(path);
        remote = *patched;
    }
    if (commonChanged && common) {
        const auto withCommon = zoneEditing::patchValue(remote, {}, {QStringLiteral("tiles"), QStringLiteral("area")},
                                                        rectArray(*common));
        if (!withCommon) return fail(path);
        remote = *withCommon;
    }

    // Сначала проверить, что получился корректный JSON, и только потом писать файл.
    QJsonParseError parseError;
    QJsonDocument::fromJson(remote, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        QMessageBox::warning(this, windowTitle(), tr("%1: the result is not valid JSON (%2). Nothing was saved.").arg(path, parseError.errorString()));
        return false;
    }
    QHash<QString, QByteArray> updates;
    updates.insert(path, remote);
    if (const auto error = zoneEditing::saveFiles(remoteResources::folder(), disk, updates); !error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    // Старый файл рядом с новым (оба были в папке) убирается в .bak: дальше читается profile.json.
    if (const QString error = remoteResources::archiveLegacyProfile(model_); !error.isEmpty()) note(error);

    // История правок переживает сохранение: команды ключуются по строкам (screenId, ключ
    // слоя) и после перечитывания модели валидны, а «Отмена» должна возвращать и правки,
    // сделанные до этой записи (иначе отменить сохранённое было бы нельзя).
    reloadModel(hasLayer() ? layer().key : QString(), true, true); // превью слоёв строится из снимка
    note(tr("Saved"));
    emit resourcesSaved();
    return true;
}

void ZoneEditorDialog::refreshRemote() {
    const QList<QObject*> widgets{fontSizeBox_, fontBoldCheck_, nameEdit_, driverBox_, touchCheck_,
                                  navModeBox_, navAxisBox_,
                                  remoteHeaderHeightBox_, remoteHeaderColorEdit_, remoteHeaderImageEdit_,
                                  remoteHeaderPinnedCheck_, remoteFooterHeightBox_, remoteFooterColorEdit_,
                                  remoteFooterImageEdit_};
    for (QObject* widget : widgets) widget->blockSignals(true);
    const auto font = remoteSchema::resolveFont({}, {}, remote_);
    fontSizeBox_->setValue(font.size.value_or(0));
    fontBoldCheck_->setChecked(font.bold);
    // П. 1.5: `display.navigation` — способ листания и направление (пусто — по умолчанию).
    const auto nav = remote_.value(QStringLiteral("display")).toObject()
                         .value(QStringLiteral("navigation")).toObject();
    const auto selectNav = [](QComboBox* box, const QString& value, const char* fallback) {
        const QString want = value.isEmpty() ? QString::fromLatin1(fallback) : value;
        for (int i = 0; i < box->count(); ++i)
            if (box->itemData(i).toString() == want) box->setCurrentIndex(i);
    };
    selectNav(navModeBox_, nav.value(QStringLiteral("mode")).toString(), "pages");
    selectNav(navAxisBox_, nav.value(QStringLiteral("axis")).toString(), "vertical");
    nameEdit_->setText(remote_.value(QStringLiteral("name")).toString());

    // W3: `connection.driver` — способ подключения, заданный пользователем; без поля в файле
    // показывается значение каталога модели. Право записи решает canWriteTo(), не этот список.
    const QString driver = remote_.value(QStringLiteral("connection")).toObject()
                               .value(QStringLiteral("driver")).toString();
    const QString shown = driver.isEmpty()
        ? fromView(harmony::linkName(harmony::modelLink(model_.toStdString())))
        : driver;
    // reload() отклоняет неизвестное имя, поэтому shown всегда есть в списке kLinkNames.
    for (int i = 0; i < driverBox_->count(); ++i)
        if (driverBox_->itemData(i).toString() == shown) {
            driverBox_->setCurrentIndex(i);
            break;
        }
    touchCheck_->setChecked(remote_.value(QStringLiteral("capabilities")).toObject().value(QStringLiteral("touch")).toBool());
    // UI6: общие шапка и подвал пульта — из `display.regions`; нет региона — поля пустые.
    const auto remoteRegions =
        remote_.value(QStringLiteral("display")).toObject().value(QStringLiteral("regions")).toObject();
    const QJsonObject header = remoteRegions.value(QStringLiteral("header")).toObject();
    const QJsonObject footer = remoteRegions.value(QStringLiteral("footer")).toObject();
    remoteHeaderHeightBox_->setValue(header.value(QStringLiteral("height")).toDouble());
    remoteHeaderColorEdit_->setText(header.value(QStringLiteral("color")).toString());
    remoteHeaderImageEdit_->setText(header.value(QStringLiteral("image")).toString());
    remoteHeaderPinnedCheck_->setChecked(header.value(QStringLiteral("pinned")).toBool());
    remoteFooterHeightBox_->setValue(footer.value(QStringLiteral("height")).toDouble());
    remoteFooterColorEdit_->setText(footer.value(QStringLiteral("color")).toString());
    remoteFooterImageEdit_->setText(footer.value(QStringLiteral("image")).toString());
    for (QObject* widget : widgets) widget->blockSignals(false);

    // Экраны, где плитки — картинки: цвет и рамка плиток там не видны.
    QStringList pictured;
    for (const Layer& l : layers_)
        if (!l.body() && !valueAt(l.screen, {QStringLiteral("cell"), QStringLiteral("image")}).toString().isEmpty())
            pictured.append(l.draft ? l.caption : RemoteView::screenModeName(l.key));
    tilesHint_->setText(pictured.isEmpty() ? QString()
        : tr("Tiles are pictures on these screens, so the tile colour and border are not visible there: %1.")
              .arg(pictured.join(QStringLiteral(", "))));
    tilesHint_->setVisible(!pictured.isEmpty());

    refreshServices(); // флажки и поля положения служебных надписей: одни на весь пульт
    refreshProfileActions();
}

// Решением владельца (02.12) редактор при выборе модели ничего не пишет: файл создаёт
// первое сохранение — по структуре заготовки, поверх неё пишутся зоны и правки.
// Существующий файл при этом не перезаписывается.
bool ZoneEditorDialog::ensureProfileFile() {
    if (!files_.value(profileSource_).isEmpty()) return true;
    if (const QString error = remoteResources::createStub(model_); !error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    const QString path = remotePath();
    QFile file(QDir(remoteResources::folder()).filePath(path));
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, windowTitle(), tr("Could not read %1.").arg(path));
        return false;
    }
    // Файл создали мы, поэтому ниже он не считается изменённым извне.
    files_.insert(profileSource_, file.readAll());
    return true;
}

void ZoneEditorDialog::createProfileFromSample() {
    const QString sample = sampleBox_->currentData().toString();
    if (sample.isEmpty() || sample == model_) {
        note(tr("Choose the model to copy the profile from."));
        return;
    }
    const QString error = remoteResources::createProfileFromSample(model_, sample);
    if (!error.isEmpty()) { note(error); return; }
    reloadModel(hasLayer() ? layer().key : QString(), false);
    note(tr("Profile copied from %1.").arg(sample));
}

void ZoneEditorDialog::refreshProfileActions() {
    const QDir dir(QDir(remoteResources::folder()).filePath(remoteResources::kRemotesDir + QLatin1Char('/') + model_));
    const bool hasProfile = QFileInfo::exists(remoteResources::profileFilePath(dir));
    createFromSampleButton_->setEnabled(!hasProfile);
    // Почему кнопка неактивна — прямо в подсказке (владелец 08.12.2026: «почему не
    // работает»): у всех моделей, кроме новых, профиль уже есть, и копирование его
    // не перезаписывает (решение 02.12).
    createFromSampleButton_->setToolTip(hasProfile
        ? tr("This model already has its own profile file; copying a sample does not overwrite it.")
        : tr("Copy the folder of the model above and replace its id. An existing profile is not overwritten."));
}

// ── Запись полей profile.json ──────────────────────────────────────────────────

void ZoneEditorDialog::reloadModel(QString target, bool keepDrafts, bool keepHistory) {
    // target по значению: ссылка на ключ слоя устарела бы, когда loadModel() заменит layers_.
    QList<Layer> drafts;
    if (keepDrafts)
        for (const Layer& l : layers_)
            if (l.draft) drafts.append(l);
    remoteResources::reload(); // превью экранов строится из снимка: сначала он, потом слои
    if (!loadModel(model_, keepHistory)) return;
    if (!drafts.isEmpty()) {
        QSignalBlocker block(layerBox_);
        for (const Layer& d : drafts) {
            layers_.append(d);
            layerBox_->addItem(d.caption);
        }
    }
    for (int i = 0; i < layers_.size(); ++i)
        if (layers_[i].key == target) {
            showLayer(i);
            return;
        }
    refreshAll(); // loadModel() уже показал корпус; черновики попали в списки
}

bool ZoneEditorDialog::modifyRemote(const TextChange& change, QString target, bool keepDrafts, bool keepHistory) {
    if (writing_) return false;
    writing_ = true;
    const auto unlock = qScopeGuard([this] { writing_ = false; });
    if (!confirmDiscard()) return false;
    // V0: точечная правка тоже пишет профиль только как profile.json.
    if (!ensureProfileFile()) return false;
    if (!adoptProfileFile()) return false;
    const QString path = remotePath();
    QByteArray disk;
    {
        // Файл закрывается сразу: на Windows открытый файл нельзя заменить при записи (QSaveFile).
        QFile file(QDir(remoteResources::folder()).filePath(path));
        if (!file.open(QIODevice::ReadOnly)) {
            QMessageBox::warning(this, windowTitle(), tr("Could not read %1.").arg(path));
            return false;
        }
        disk = file.readAll();
    }
    // Правка точечная и ложится на текущий файл: внешние изменения в остальных местах сохраняются.
    QByteArray text = remoteResources::currentSchema(disk, model_);
    // Отложенные правки полей записываются вместе со структурной: перечитывание модели
    // после записи уничтожило бы их, а терять правки владельца нельзя.
    for (const PendingEdit& edit : pending_) {
        const auto patched = zoneEditing::patchValue(text, edit.screenId, edit.keys, edit.value);
        if (!patched) {
            QMessageBox::warning(this, windowTitle(), tr("Could not update %1: the file structure is not recognised.").arg(path));
            return false;
        }
        text = *patched;
    }
    const auto changed = change(text);
    if (!changed) {
        QMessageBox::warning(this, windowTitle(), tr("Could not update %1: the file structure is not recognised.").arg(path));
        return false;
    }
    if (*changed == disk) return true;
    QJsonParseError parseError;
    QJsonDocument::fromJson(*changed, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        QMessageBox::warning(this, windowTitle(), tr("%1: the result is not valid JSON (%2). Nothing was saved.").arg(path, parseError.errorString()));
        return false;
    }
    if (const auto error = zoneEditing::saveFiles(remoteResources::folder(), {{path, disk}}, {{path, *changed}}); !error.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), error);
        return false;
    }
    reloadModel(target, keepDrafts, keepHistory);
    note(tr("Saved"));
    emit resourcesSaved();
    return true;
}

QJsonValue ZoneEditorDialog::originalValueFor(const QString& screenId, const QStringList& keys) const {
    if (screenId.isEmpty()) return valueAt(baseRemote_, keys);
    for (const auto& value : baseRemote_.value(QStringLiteral("screens")).toArray()) {
        const auto screen = value.toObject();
        if (screen.value(QStringLiteral("id")).toString() == screenId) return valueAt(screen, keys);
    }
    return QJsonValue();
}

void ZoneEditorDialog::applyRegionChanges(const QString& screenId, const QList<RegionChange>& changes) {
    if (changes.isEmpty()) return;
    for (const RegionChange& change : changes) {
        bool draft = false;
        if (screenId.isEmpty()) {
            setValueAt(remote_, change.keys, change.value);
        } else {
            for (Layer& l : layers_) {
                if (l.key != screenId) continue;
                draft = l.draft;
                setValueAt(l.screen, change.keys, change.value);
                break;
            }
        }
        // Черновика в файле ещё нет: откладывать для него нечего — «Создать экран» запишет весь объект.
        if (draft) continue;
        // Значение, равное файловому, — не правка: убрать его из pending_, чтобы отмена всей
        // команды не оставляла модель «грязной» и «Сохранить изменения» не писало то же самое.
        const QString key = pendingKey(screenId, change.keys);
        if (change.value == originalValueFor(screenId, change.keys)) pending_.remove(key);
        else pending_.insert(key, PendingEdit{screenId, change.keys, change.value});
    }
    liveScreen_.reset(); // введённый цвет стал частью черновика: превью рисуется по нему
    liveTiles_.reset();
    if (hasLayer()) refreshAll();
    else {
        refreshRemote();
        saveButton_->setEnabled(isDirty());
        updateTitle();
    }
}

void ZoneEditorDialog::setRemoteBandField(const QString& band, const QStringList& suffix, const QJsonValue& value,
                                          const QString& text) {
    if (writing_ || model_.isEmpty()) return;
    const QStringList base{QStringLiteral("display"), QStringLiteral("regions"), band};
    const QStringList keys = base + suffix;
    const QJsonValue before = valueAt(remote_, keys);
    if (before == value) return; // нечего менять

    QList<RegionChange> after{{keys, value}};
    // Высота не больше нуля — регион недействителен: убирается целиком (правило screenRegions).
    if (suffix.size() == 1 && suffix.first() == QLatin1String("height") && value.isDouble() &&
        value.toDouble() <= 0)
        after = QList<RegionChange>{{base, QJsonValue(QJsonValue::Undefined)}};
    undo_.push(new RegionCommand(this, QString(), {RegionChange{keys, before}}, after, text));
}

void ZoneEditorDialog::setRemoteField(const QStringList& keys, const QJsonValue& value) {
    if (writing_ || model_.isEmpty() || valueAt(remote_, keys) == value) return;
    const QJsonValue before = valueAt(remote_, keys);
    // Отложенная запись: черновик и история правок — файл ждёт «Сохранить изменения».
    undo_.push(new RegionCommand(this, QString(), {RegionChange{keys, before}},
                                 {RegionChange{keys, value}}, tr("Change setting")));
}

void ZoneEditorDialog::setScreenField(const QStringList& keys, const QJsonValue& value) {
    if (writing_ || !hasLayer() || layer().body() || valueAt(layer().screen, keys) == value) return;
    Layer& l = layer();
    if (l.draft) {
        // Черновик живёт только в редакторе: поле меняет его вид, файл не трогаем.
        setValueAt(l.screen, keys, value);
        liveScreen_.reset();
        updateScreenBackdrop();
        refreshScreens();
        refreshRemote();
        return;
    }
    const QString screenId = l.layout;
    const QJsonValue before = valueAt(l.screen, keys);
    undo_.push(new RegionCommand(this, screenId, {RegionChange{keys, before}},
                                 {RegionChange{keys, value}}, tr("Change setting")));
}

void ZoneEditorDialog::previewScreenField(const QStringList& keys, const QString& text) {
    if (!hasLayer() || layer().body()) return;
    const QString colour = text.trimmed();
    if (!colour.isEmpty() && !QColor::isValidColorName(colour)) return; // недописанный цвет не показываем
    QJsonObject screen = liveScreen_.value_or(layer().screen);
    setValueAt(screen, keys, colour.isEmpty() ? QJsonValue(QJsonValue::Undefined) : QJsonValue(colour));
    liveScreen_ = screen;
    updateScreenBackdrop();
}

void ZoneEditorDialog::previewTiles(const QString& key, const QString& text) {
    const QString colour = text.trimmed();
    if (!colour.isEmpty() && !QColor::isValidColorName(colour)) return;
    QJsonObject tiles = liveTiles_.value_or(remote_.value(QStringLiteral("tiles")).toObject());
    if (colour.isEmpty()) tiles.remove(key);
    else tiles.insert(key, colour);
    liveTiles_ = tiles;
    updateScreenBackdrop(); // на корпусе экрана нет: цвет будет виден при переходе на экран
}

std::optional<QJsonValue> ZoneEditorDialog::colourValue(QLineEdit* input) {
    const QString text = input->text().trimmed();
    if (text.isEmpty()) return QJsonValue(QJsonValue::Undefined);
    if (QColor::isValidColorName(text)) return QJsonValue(text);
    note(tr("Not a valid colour: %1").arg(text));
    liveScreen_.reset();
    liveTiles_.reset();
    refreshScreens();
    refreshRemote();
    updateScreenBackdrop();
    return std::nullopt;
}

std::optional<QJsonValue> ZoneEditorDialog::imageValue(QLineEdit* input) {
    const QString text = QDir::fromNativeSeparators(input->text().trimmed());
    if (text.isEmpty()) return QJsonValue(QJsonValue::Undefined);
    // Загрузчик читает картинки только из sprites/ и папок пультов (.png, .svg).
    const bool managed = (text.startsWith(remoteResources::kSpritesDir + QLatin1Char('/')) ||
                          text.startsWith(remoteResources::kRemotesDir + QLatin1Char('/'))) &&
                         (text.endsWith(QLatin1String(".png")) || text.endsWith(QLatin1String(".svg"))) &&
                         !text.contains(QLatin1String(".."));
    const bool exists = QFileInfo::exists(QDir(remoteResources::folder()).filePath(text)) ||
                        !remoteResources::data(QStringLiteral(":/res/") + text).isEmpty();
    if (managed && exists) return QJsonValue(text);
    note(managed ? tr("Picture %1 was not found in the resources folder.").arg(text)
                 : tr("A picture must be a .png or .svg file in the sprites folder or in the folder of a remote: %1").arg(text));
    refreshScreens();
    return std::nullopt;
}

bool ZoneEditorDialog::browseImage(QLineEdit* input) {
    const QDir root(remoteResources::folder());
    const QString current = input->text().trimmed();
    const QString start = current.isEmpty() ? root.filePath(QStringLiteral("sprites")) : root.filePath(current);
    const QString file = QFileDialog::getOpenFileName(this, tr("Choose a picture"), start, tr("Pictures (*.png *.svg)"));
    if (file.isEmpty()) return false;
    const QString relative = root.relativeFilePath(file);
    if (relative.startsWith(QLatin1String("..")) || QDir::isAbsolutePath(relative)) {
        note(tr("Copy the picture into the sprites folder of the resources folder first, then choose it there."));
        return false;
    }
    input->setText(relative);
    return true;
}

bool ZoneEditorDialog::confirmDiscard() {
    if (!isDirty()) return true;
    QMessageBox ask(QMessageBox::Question, windowTitle(), tr("The zones have unsaved changes."),
                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, this);
    ask.setDefaultButton(QMessageBox::Save);
    switch (ask.exec()) {
    case QMessageBox::Save: return save();
    case QMessageBox::Discard: return true;
    default: return false;
    }
}

} // namespace harmony::app
