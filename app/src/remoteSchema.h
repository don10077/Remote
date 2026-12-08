#pragma once

/**
 * @file remoteSchema.h
 * @brief Чтение схемы профиля пульта: каскад стиля ячейки (`zoneEditor:C3`) и встроенные
 *        значения по умолчанию, которые раньше были зашиты в `remoteViewPaint.cpp` (U8).
 *
 * Стиль решается по уровням: сама ячейка → `cell` экрана → `tiles` пульта → группа вида
 * (таблица каталога, решение владельца 28.11) → встроенный дефолт. Значение берётся с первого
 * уровня, где оно есть. Пустая строка, `null`, некорректный цвет и слово не из списка значений —
 * «не задано»: уровень пропускается.
 */

#include <QColor>
#include <QFont>
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <cmath>
#include <optional>

namespace harmony::app::remoteSchema {

/// Встроенный дефолт стиля ячейки (шаг U8: это значения из `remoteViewPaint.cpp`).
inline const QColor kDefaultTileColour("#0b3442");
inline const QColor kDefaultBorderColour("#ffffff");
inline const QColor kDefaultTextColour("#ffffff");
inline const QString kDefaultImageFit = QStringLiteral("stretch");
/// Возможные значения `imageFit` по порядку (шаг UI7): список поля «Вписать картинку»;
/// те же слова читает `imageFitValue()` каскада.
inline QStringList imageFits() {
    return {kDefaultImageFit, QStringLiteral("contain"), QStringLiteral("cover")};
}
inline const qreal kDefaultRadius = 6.0;

/// Значения `textAlign` и `textWeight` — только эти слова; остальные не являются значением.
inline const QString kAlignLeft = QStringLiteral("left");
inline const QString kAlignCenter = QStringLiteral("center");
inline const QString kAlignRight = QStringLiteral("right");
inline const QString kWeightNormal = QStringLiteral("normal");
inline const QString kWeightBold = QStringLiteral("bold");

/// Содержимое плитки (шаг `V6a`): что показывать. `icon-text` без значка решается как `text`,
/// `icon` без значка — тоже как `text`.
inline const QString kContentIcon = QStringLiteral("icon");
inline const QString kContentText = QStringLiteral("text");
inline const QString kContentIconText = QStringLiteral("icon-text");

/// Где значок при `icon-text`.
inline const QString kIconLeft = QStringLiteral("left");
inline const QString kIconTop = QStringLiteral("top");

/// `iconSize` — доля меньшей стороны плитки; она задаёт высоту значка, а ширина — высота ×
/// отношение картинки (решение владельца 28.11: значок сохраняет отношение файла, не квадрат).
/// Число вне 0.1…1.0 — не значение.
inline const qreal kIconSizeMin = 0.1;
inline const qreal kIconSizeMax = 1.0;
/// Встроенный дефолт доли — по положению значка (шаг `V6a`).
inline const qreal kDefaultIconSizeTop = 0.45;
inline const qreal kDefaultIconSizeLeft = 0.35;

/// `textLines` — максимум строк подписи; значения — 1 и 2.
inline const int kDefaultTextLines = 2;

/// Диапазон поля размера текста в редакторе (шаг `V6f`): 7…40 px — решение программы,
/// измерений за ним нет; измеренные размеры лежат внутри (13–19 px у 900).
inline constexpr int kTextSizeMin = 7;
inline constexpr int kTextSizeMax = 40;

/// Прежнее правило подбора размера подписи по высоте ячейки (0.72) — «подобрано по rect».
/// Названо источником (правило 9): по нему редактор показывает размер подписи, у которой
/// числа нет ни на одном уровне.
inline constexpr qreal kLabelFitFactor = 0.72;

/// Правило размера шрифта одно (шаг `V6e`): доля меньшей стороны плитки. Долю задаёт группа вида
/// в таблице каталога; для моделей вне групп работает встроенный дефолт — 0.22, решение
/// программы, подобранное так, чтобы вид плиток остался прежним (14 px при плитке ~60 px).
inline const qreal kDefaultTextRatio = 0.22;

/// Шрифт подписи: размер и толщина.
struct Font {
    std::optional<int> size;   ///< px; нет — подобрать по rect
    bool bold = true;          ///< `weight`: normal | bold
};

/// Стиль ячейки после каскада: cell → screen.cell → tiles → группа вида → встроенный дефолт.
struct CellStyle {
    QColor color = kDefaultTileColour;       ///< заливка плитки
    QColor border = kDefaultBorderColour;    ///< рамка плитки
    QColor textColor = kDefaultTextColour;   ///< цвет подписи (`text` схемы v1 — тот же ключ)
    QString image;                           ///< картинка плитки; пусто — её нет
    QString imageFit = kDefaultImageFit;     ///< "stretch" | "contain" | "cover"
    qreal radius = kDefaultRadius;
    bool shadow = false;
    int textAlign = Qt::AlignHCenter | Qt::AlignVCenter;   ///< "left" | "center" | "right"
    std::optional<int> textSize;                       ///< px; нет — размер подбирается по rect
    bool bold = true;                                  ///< `textWeight`: "normal" | "bold"
    QString content = kContentIconText;                ///< "icon" | "text" | "icon-text" (шаг V6a)
    QString iconPosition = kIconTop;                   ///< "left" | "top" (шаг V6a)
    std::optional<qreal> iconSize;                     ///< доля меньшей стороны; нет — дефолт по положению
    int textLines = kDefaultTextLines;                 ///< 1 | 2 (шаг V6a)
    std::optional<qreal> textRatio;                    ///< доля группы вида для размера шрифта (шаг V6e)

    /// Картинка главнее заливки: если на любом уровне есть `image`, плитка рисуется картинкой.
    [[nodiscard]] bool hasImage() const { return !image.isEmpty(); }

    /// Значок показывается: содержимое `icon` или `icon-text`, и значок есть в данных.
    [[nodiscard]] bool showsIcon(bool hasIconData) const {
        return hasIconData && content != kContentText;
    }

    /// Доля меньшей стороны для значка: значение стиля, иначе дефолт по положению.
    [[nodiscard]] qreal iconSizeFor() const {
        return iconSize.value_or(iconPosition == kIconLeft ? kDefaultIconSizeLeft : kDefaultIconSizeTop);
    }

    /// Размер шрифта подписи (шаг `V6e`): число из данных главнее, иначе доля группы вида,
    /// иначе встроенный дефолт. Одно правило для обоих путей рендера.
    [[nodiscard]] int textPixels(qreal smallerSide) const {
        if (textSize) return *textSize;
        return static_cast<int>(std::llround(smallerSide * textRatio.value_or(kDefaultTextRatio)));
    }
};

/**
 * @brief Стиль ячейки экрана по каскаду.
 * @param cell сама ячейка (`screens[].cells[]`)
 * @param screen экран ячейки (его `cell`)
 * @param remote профиль пульта (его `tiles`); `id` профиля — строка каталога, по которой
 *               берётся группа вида (шаг `V6e`)
 * @param hasIconData показывается ли у ячейки значок (шаг `V6f`): без значка текст по центру,
 *               с значком слева — по левому краю; `nullopt` — неизвестно (редактор), решается
 *               по `content`: `text` — текста без значка
 * @return Стиль; на уровнях без значения — встроенный дефолт.
 */
[[nodiscard]] CellStyle resolveCellStyle(const QJsonObject& cell, const QJsonObject& screen,
                                         const QJsonObject& remote,
                                         std::optional<bool> hasIconData = std::nullopt);

/**
 * @brief Уровень, откуда взято значение ключа (нужно редактору, чтобы показать источник).
 * @param cell сама ячейка (`screens[].cells[]`)
 * @param screen экран ячейки (его `cell`)
 * @param remote профиль пульта (его `tiles`)
 * @param key ключ стиля: `content`, `iconPosition`, `iconSize`, `textLines`, `textAlign`,
 *            `textSize`
 * @return `cell`, `screen`, `tiles`, `view group` или `fonts` (группа шрифта); пусто —
 * встроенный дефолт или правило подбора по rect. Пустая строка и `null` — не значение,
 * уровень пропускается.
 */
[[nodiscard]] QString styleLevel(const QJsonObject& cell, const QJsonObject& screen,
                                 const QJsonObject& remote, const QString& key);

/**
 * @brief Раскладка содержимого плитки (шаг `V6a`): значок, область подписи и строки текста.
 *
 * Один источник вида для обоих путей рендера: раньше вид выбирался условиями «по ширине
 * плитки» и «по виду экрана» (нарушение правила единой схемы). Здесь решение только из
 * стиля и данных: `content`, `iconPosition`, `iconSize`, `textLines`, `textAlign`.
 * Значок сохраняет отношение картинки (решение владельца 28.11): доля меньшей стороны задаёт
 * высоту, ширина = высота × отношение; если ширина не помещается, значок уменьшается,
 * отношение сохраняется. Размер шрифта — одно правило (шаг `V6e`): число из данных, иначе
 * доля группы вида, иначе встроенная доля.
 */
struct TileLayout {
    QRectF icon;             ///< пустой — значка нет (`content: text` или значка нет в данных)
    QRectF text;             ///< область строк подписи
    QStringList lines;       ///< строки; последняя с многоточием, если текст не влез
    int textAlign = Qt::AlignHCenter | Qt::AlignVCenter;   ///< выравнивание строк (из стиля)
    int pixels = 0;          ///< размер шрифта по правилу стиля (шаг V6e)
    int lineHeight = 0;      ///< высота строки для расстановки строк в области
};

/**
 * @brief Раскладка contents плитки по данным стиля.
 * @param rect плитка (прямоугольник ячейки)
 * @param style стиль ячейки после каскада
 * @param hasIcon есть ли значок в данных конфигурации для этой ячейки
 * @param text подпись ячейки
 * @param font шрифт подписи: берётся семейство и толщина, размер задаёт правило стиля
 * @param aspect отношение ширины к высоте картинки значка; 0 или меньше — квадрат
 * @return Значок и строки; значок и текст не пересекаются, текст не выходит за плитку.
 */
[[nodiscard]] TileLayout layoutTile(QRectF rect, const CellStyle& style, bool hasIcon,
                                    const QString& text, const QFont& font, qreal aspect = 1.0);

/**
 * @brief Шрифт подписи ячейки (`V6g`).
 *
 * Один шрифт пульта (`fonts` — объект `{size, weight}`) применяется ко всему тексту.
 * Прямые ключи решаются по уровням каскада (cell → screen.cell → tiles) и главнее одного
 * шрифта. Старые роли `header`, `clock`, `footer`, `tiles` сводятся к одному значению:
 * размер — наименьший явный, вес — из `tiles`, иначе встроенный жирный. Группы
 * `screen.fonts` и `cell.font` больше не читаются. Встроенного размера нет — подобрать
 * по rect; толщина по умолчанию — `bold`.
 */
[[nodiscard]] Font resolveFont(const QJsonObject& cell, const QJsonObject& screen,
                               const QJsonObject& remote);

/**
 * @brief Регионы экрана (шаг `zoneEditor:D1`).
 *
 * Каскад по каждому ключу: `screen.regions.X` → `display.regions.X` → `background.X` (v1);
 * `null` убирает регион. Пустой прямоугольник — региона нет.
 */
struct ScreenRegions {
    bool any = false;                              ///< хотя бы один регион задан данными
    QRectF header, body, footer, left, right;   ///< пустой — региона нет
    QRectF tiles;                                ///< зона плиток: `body.rect`, иначе body
    QColor headerColor, footerColor, leftColor, rightColor;   ///< невалидный — регион прозрачен
    QString headerImage, footerImage;            ///< спрайт шапки/подвала; пусто — заливка цветом
    bool headerPinned = false;
    int leftButtons = 0, rightButtons = 0;       ///< физические зоны `SoftLeftN`/`SoftRightN`
};

/**
 * @brief Регионы экрана по каскаду данных профиля.
 * @param screen экран (`regions`, v1 `background.header|footer`, `ref`)
 * @param remote профиль пульта (`display.regions`, `hardware.zones`)
 * @return Регионы; шапка сверху на всю ширину, подвал снизу, боковые — между ними,
 *         body — остаток (или явный `body.rect`).
 */
[[nodiscard]] ScreenRegions screenRegions(const QJsonObject& screen, const QJsonObject& remote);

/**
 * @brief Правило C5: полосы `background.header|footer` экранов становятся `regions`.
 *
 * Объект полосы переносится как есть; у шапки ставится `pinned: true`. Меняет все экраны
 * сразу — наведение единой схемы (UI6 п. 4 зовёт это при сохранении редактора).
 * @param remote профиль пульта (JSON по ссылке).
 * @return Есть ли изменения.
 */
bool moveBackgroundBands(QJsonObject& remote);

/**
 * @brief Правило C5: одинаковые `regions.header`/`footer` всех экранов поднимаются в `display.regions`.
 *
 * Нужно минимум два экрана; регион переносится только когда он есть и совпадает у всех.
 * @param remote профиль пульта (JSON по ссылке).
 * @return Есть ли изменения.
 */
bool hoistCommonRegions(QJsonObject& remote);

[[nodiscard]] bool migrateV1toV2(QJsonObject& remote);

} // namespace harmony::app::remoteSchema
