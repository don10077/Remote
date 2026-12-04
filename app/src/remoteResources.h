#pragma once

#include <QByteArray>
#include <QColor>
#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>

class QDir;

namespace harmony::app::remoteResources {
/// Корень ресурсов приложения в ресурс-пакете: `:/res/`.
inline const QString kResourcePrefix = QStringLiteral(":/res/");
/// Папка моделей внутри ресурсов: `remotes`.
inline const QString kRemotesDir = QStringLiteral("remotes");
/// Папка картинок экранов внутри ресурсов: `sprites`.
inline const QString kSpritesDir = QStringLiteral("sprites");
/// Имя файла профиля в папке пульта.
inline const QString kProfileFile = QStringLiteral("profile.json");
/// Имя фото модели в папке пульта.
inline const QString kPhotoFile = QStringLiteral("photo.png");
/// Старое имя файла профиля (до 2026-11): читается, если profile.json ещё нет.
inline const QString kLegacyProfileFile = QStringLiteral("remote.json");
/// Суффикс, под которым остаётся старый файл после первой записи профиля.
inline const QString kLegacyProfileBackup = QStringLiteral("remote.json.bak");

/**
 * @brief Путь к файлу профиля в папке пульта.
 * @return `profile.json`, если он есть; иначе `remote.json`; иначе `profile.json` (имя для записи).
 */
QString profileFilePath(const QDir& modelDir);

/// Рабочая папка resources рядом с исполняемым файлом, независимо от настроек и cwd.
QString folder();
/**
 * @brief Создать папку и восстановить отсутствующие штатные ресурсы.
 * @param root Рабочая папка; явный путь используется также для изолированных тестов.
 * Существующие файлы, включая изменённые и некорректные, не перезаписываются.
 * @return Пустая строка — успех, иначе диагностика с путём.
 */
QString prepareFolder(const QString& root = folder());
/// Подготовить папку и атомарно прочитать её. Ошибка сохраняет прежний снимок.
QString reload(const QString& root = folder());

/**
 * @brief Модели для редактора зон: весь каталог и папки внешних ресурсов.
 *
 * В списке и модели каталога без папки оформления: для них редактор создаёт заготовку
 * (`createStub`) или копирует оформление другой модели (`createProfileFromSample`).
 * В отличие от harmony::remoteProfiles, включаются новые папки `remotes/<id>/`
 * даже тогда, когда reload() отклонил их файл профиля: зоны такой модели
 * всё равно нужно уметь открыть и исправить.
 * @param root Корень папки ресурсов; явный путь используется в тестах.
 */
QStringList modelIds(const QString& root = folder());

/**
 * @brief Создать оформление модели копированием папки другой модели (V1, OD10).
 *
 * Исходная папка не меняется: копируются её файлы, а в copied `profile.json`
 * заменяется только `id`. Исходная модель без профиля образцом быть не может;
 * существующий файл профиля модели не перезаписывается.
 * @param modelId id пульта (имя папки `remotes/<id>/`).
 * @param sampleId id модели, оформление которой копируется.
 * @param root Корень папки ресурсов; явный путь используется в тестах.
 * @return Пустая строка — папка создана; иначе диагностика с путём.
 */
QString createProfileFromSample(const QString& modelId, const QString& sampleId, const QString& root = folder());

/**
 * @brief Создать заготовку профиля для папки `remotes/<id>/`, где есть только photo.png.
 *
 * Размер берётся из PNG, зон нет, один экран `devices` 232×290 с чёрным фоном. Существующий
 * файл профиля (profile.json или старый remote.json) не изменяется. Заготовка проходит
 * проверку reload(), если id папки допустим.
 * @param modelId id пульта (имя папки).
 * @param root Корень папки ресурсов; явный путь используется в тестах.
 * @return Пусто — файл есть или создан; иначе текст ошибки (нет photo.png, не PNG, не записан).
 */
QString createStub(const QString& modelId, const QString& root = folder());

/**
 * Зоны фона экрана `background.header|body|footer` в единицах `ref`.
 * Зона без `color` прозрачна: под ней видна картинка или «стекло» фона.
 */
struct ScreenZones {
    bool any = false;      ///< в background есть хотя бы одна из зон
    QRectF header, body, footer; ///< прямоугольники; footer пустой, если подвала нет
    QColor headerColor, footerColor; ///< невалидный цвет — зона прозрачна
};
/**
 * @brief Разобрать зоны фона экрана.
 * @param screen Экран из профиля пульта (нужны `ref` и `background`).
 * @return `any == false`, если зон нет или высоты не помещаются в экран (шапка + подвал ≥ высота).
 */
ScreenZones screenZones(const QJsonObject& screen);
/**
 * @brief Зоны экрана как обёртка над `screenRegions()` (шаг `zoneEditor:D1`).
 * @param screen Экран из профиля пульта.
 * @param remote Профиль пульта — дефолты `display.regions` и `hardware.zones`.
 * @return Те же три зоны, что и у модели регионов; `any` — когда хотя бы один регион задан
 *         данными и помещается в экран.
 */
ScreenZones screenZones(const QJsonObject& screen, const QJsonObject& remote);

/// Прочитать ресурс по штатному пути :/res/... из последнего корректного снимка.
QByteArray data(const QString& path);
/**
 * @brief Описание пульта из последнего корректного снимка.
 *
 * Это профиль пульта после перевода старой схемы (migrateRemote) и normalizeRemote():
 * у всех ячеек экранов есть `rect`. Других файлов описания пульта нет.
 * @param modelId id пульта (папка `remotes/<id>/`).
 * @return Пустой объект — пульта нет в снимке или он пропущен из-за ошибок.
 */
QJsonObject remote(const QString& modelId);

/// Профиль пульта как файл: текст на диске и описание, разобранное из этого же текста.
struct RemoteFile {
    QString path;        ///< путь для записи от корня папки ресурсов: `remotes/<id>/profile.json`
    QString sourcePath;  ///< где файл лежит сейчас: `profile.json` или старый `remote.json`; пусто — только встроенный
    QByteArray text;     ///< текст файла; пусто — файла нет ни в папке, ни во встроенных ресурсах
    QByteArray current;  ///< text в текущей схеме: сам text либо переведённый migrateRemote() файл
    QJsonObject remote;  ///< описание, как его видит reload(): migrateRemote() и normalizeRemote()
    QString error;       ///< ошибка чтения или разбора JSON; пусто — описание разобрано
};
/**
 * @brief Прочитать профиль пульта для правки.
 *
 * В отличие от remote() читает файл с диска, а не снимок: правка должна опираться на точный
 * текст файла (точечная замена фрагментов, проверка внешних изменений). Открывает и пульты,
 * которые reload() отклонил. Если файла в папке нет — встроенное описание. Читается
 * `profile.json`, а пока его нет — старый `remote.json` (sourcePath называет прочитанный файл).
 * @param modelId id пульта (папка `remotes/<id>/`).
 * @param root Корень папки ресурсов; явный путь используется в тестах.
 */
RemoteFile readRemote(const QString& modelId, const QString& root = folder());
/**
 * @brief Текст профиля пульта в текущей схеме.
 * @return Сам `text`, если перевод не нужен или текст не разобран; иначе описание после
 *         migrateRemote() с отступами (так редактор сразу записывает файл в новой схеме).
 */
QByteArray currentSchema(const QByteArray& text, const QString& modelId);
/**
 * @brief Поставить ячейки экрана по сетке.
 *
 * Ячейкам без `rect`, но с `col`/`row`, вычисляется `rect` в единицах `ref` по `grid`
 * (`cols`, `rows`, `gap`, по умолчанию 4; `colSpan`/`rowSpan` — по умолчанию 1) внутри зоны
 * плиток: регион `body` (переопределение экрана, иначе дефолт пульта), а без него — v1
 * `grid.area` экрана, иначе v1 `tiles.area` пульта, а без обеих — по всему экрану;
 * без `kind` они становятся `ScreenSlot`. Остальное не меняется.
 * @param screen Экран из `screens` профиля пульта.
 * @param remote Профиль пульта (`display.regions` и v1 `tiles.area`).
 * @return Экран с достроенными `rect`; без сетки — как есть.
 */
QJsonObject normalizeScreen(QJsonObject screen, const QJsonObject& remote = {});
/// normalizeScreen() для всех экранов пульта; зона плиток — регион body.
QJsonObject normalizeRemote(QJsonObject remote);
/// Версия снимка для сброса кэшей изображений и геометрии.
quint64 revision();
/// Пользовательские модели, пропущенные последним reload() из-за ошибок: сами ошибки не мешают остальным пультам.
QStringList skipped();
/// Файлы профиля в старой схеме, которые последний reload() перевёл на новую в памяти.
QStringList migratedByReload();
/**
 * @brief Предупреждения последнего reload(): модель загружена, но данные расходятся.
 *
 * Сейчас одно: в папке пульта лежат и `profile.json`, и старый `remote.json` — используется
 * `profile.json` (правило 18: названы оба файла). Модель при этом загружается.
 */
QStringList profileWarnings();
/**
 * @brief Переводит описание пульта прошлой версии программы на текущую схему.
 *
 * Из блока `connection` убираются `format`, `configFormat` и `transport` (W3: формат больше не
 * участвует); `driver` остаётся — это способ связи, заданный пользователем, и он важнее
 * каталога модели. Старые имена значений (`hid`, `harmony900`) переводятся на текущие.
 * Поля style и compact экранов (→ картинка фона с шапкой и panel.text) и поле touch экранов
 * (→ capabilities.touch пульта). Недостающие значения берутся у встроенного описания того же пульта.
 * Остальное не меняется.
 * @return true, если что-то изменилось.
 */
bool migrateRemote(QJsonObject& remote, const QString& modelId);
/// Ошибка конфигурации пульта, пропущенного последним reload(); пустая строка — ошибок нет.
QString modelError(const QString& id);
/// Идентификаторы пультов, пропущенных последним reload() из-за ошибок конфигурации.
QStringList skippedIds();

/**
 * @brief Убрать старый файл профиля после первой записи `profile.json`.
 *
 * `remote.json` переименовывается в `remote.json.bak` (существующий .bak заменяется): файл
 * пользователя не удаляется, а повторное чтение уже берёт `profile.json`. Ничего не делает,
 * если старого файла нет или `profile.json` ещё не записан.
 * @param modelId id пульта (папка `remotes/<id>/`).
 * @param root Корень папки ресурсов; явный путь используется в тестах.
 * @return Пустая строка — успех или делать нечего; иначе диагностика с путём.
 */
QString archiveLegacyProfile(const QString& modelId, const QString& root = folder());

/**
 * @brief Перевести старый файл профиля на новое имя перед первой записью.
 *
 * Прежний текст сохраняется как `remote.json.bak`, после чего `remote.json` переименовывается
 * в `profile.json`: запись пойдёт уже в новый файл, а старый не теряется. Ничего не делает,
 * если старого файла нет или `profile.json` уже существует.
 * @param modelId id пульта (папка `remotes/<id>/`).
 * @param root Корень папки ресурсов; явный путь используется в тестах.
 * @return Пустая строка — успех или делать нечего; иначе диагностика с путём.
 */
QString adoptLegacyProfile(const QString& modelId, const QString& root = folder());

/**
 * @brief Файлы текущего снимка для выгрузки, пути относительно корня папки ресурсов.
 * @param modelId Модель (`remotes/<id>/…`); пустая строка — все ресурсы, включая общие `sprites/`.
 * @return Отсортированный список вида `remotes/900/profile.json`; пустой — модели нет в снимке.
 */
QStringList exportFiles(const QString& modelId);

/**
 * @brief Записать файлы снимка в папку в той же структуре, что читает reload().
 *
 * Существующие файлы заменяются (через QSaveFile), недостающие папки создаются.
 * @param target Корень папки ресурсов.
 * @param files Пути из exportFiles().
 * @return Пустая строка — успех, иначе диагностика с путём файла.
 */
QString exportTo(const QString& target, const QStringList& files);

/**
 * @brief Что наблюдать во внешней папке для автоперечитывания.
 *
 * Сама папка, `remotes/`, папки моделей, `sprites/` с подпапками и файлы
 * .json/.png/.svg в них. Папки нужны, чтобы заметить новые файлы и сохранение
 * через переименование, файлы — правку на месте.
 * @return Пустой список, если папка ресурсов не существует.
 */
QStringList watchPaths(const QString& root = folder());
}
