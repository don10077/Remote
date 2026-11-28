#pragma once

/**
 * @file remoteSchema.h
 * @brief Чтение схемы профиля пульта: каскад стиля ячейки (`zoneEditor:C3`) и встроенные
 *        значения по умолчанию, которые раньше были зашиты в `remoteViewPaint.cpp` (U8).
 *
 * Стиль решается по уровням: сама ячейка → `cell` экрана → `tiles` пульта → встроенный
 * дефолт. Значение берётся с первого уровня, где оно есть. Пустая строка, `null`,
 * некорректный цвет и слово не из списка значений — «не задано»: уровень пропускается.
 */

#include <QColor>
#include <QFont>
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QString>
#include <QStringList>

#include <optional>

namespace harmony::app::remoteSchema {

/// Встроенный дефолт стиля ячейки (шаг U8: это значения из `remoteViewPaint.cpp`).
inline const QColor kDefaultTileColour("#0b3442");
inline const QColor kDefaultBorderColour("#ffffff");
inline const QColor kDefaultTextColour("#ffffff");
inline const QString kDefaultImageFit = QStringLiteral("stretch");
inline const qreal kDefaultRadius = 6.0;

/// Значения `textAlign` и `textWeight` — только эти слова; остальные не являются значением.
inline const QString kAlignLeft = QStringLiteral("left");
inline const QString kAlignCenter = QStringLiteral("center");
inline const QString kAlignRight = QStringLiteral("right");
inline const QString kWeightNormal = QStringLiteral("normal");
inline const QString kWeightBold = QStringLiteral("bold");

/// Имена групп шрифтов (решение владельца 25.11): размер и толщина подписи.
inline const QString kFontHeader = QStringLiteral("header");
inline const QString kFontClock = QStringLiteral("clock");
inline const QString kFontFooter = QStringLiteral("footer");
inline const QString kFontTiles = QStringLiteral("tiles");

/// Содержимое плитки (шаг `V6a`): что показывать. `icon-text` без значка решается как `text`,
/// `icon` без значка — тоже как `text`.
inline const QString kContentIcon = QStringLiteral("icon");
inline const QString kContentText = QStringLiteral("text");
inline const QString kContentIconText = QStringLiteral("icon-text");

/// Где значок при `icon-text`.
inline const QString kIconLeft = QStringLiteral("left");
inline const QString kIconTop = QStringLiteral("top");

/// `iconSize` — доля меньшей стороны плитки (значок — квадрат). Число вне 0.2…0.8 — не значение.
inline const qreal kIconSizeMin = 0.2;
inline const qreal kIconSizeMax = 0.8;
/// Встроенный дефолт доли — по положению значка (шаг `V6a`).
inline const qreal kDefaultIconSizeTop = 0.45;
inline const qreal kDefaultIconSizeLeft = 0.35;

/// `textLines` — максимум строк подписи; значения — 1 и 2.
inline const int kDefaultTextLines = 2;

/// Шрифт подписи: размер и толщина.
struct Font {
    std::optional<int> size;   ///< px; нет — подобрать по rect
    bool bold = true;          ///< `weight`: normal | bold
};

/// Стиль ячейки после каскада: cell → screen.cell → tiles → встроенный дефолт.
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
};

/**
 * @brief Стиль ячейки экрана по каскаду.
 * @param cell сама ячейка (`screens[].cells[]`)
 * @param screen экран ячейки (его `cell`)
 * @param remote профиль пульта (его `tiles`)
 * @return Стиль; на уровнях без значения — встроенный дефолт.
 */
[[nodiscard]] CellStyle resolveCellStyle(const QJsonObject& cell, const QJsonObject& screen,
                                         const QJsonObject& remote);

/**
 * @brief Уровень, откуда взято значение ключа (нужно редактору, чтобы показать источник).
 * @param cell сама ячейка (`screens[].cells[]`)
 * @param screen экран ячейки (его `cell`)
 * @param remote профиль пульта (его `tiles`)
 * @param key ключ стиля: `content`, `iconPosition`, `iconSize`, `textLines`, `textAlign`
 * @return `cell`, `screen` или `tiles`; пусто — встроенный дефолт. Пустая строка и `null` —
 * не значение, уровень пропускается.
 */
[[nodiscard]] QString styleLevel(const QJsonObject& cell, const QJsonObject& screen,
                                 const QJsonObject& remote, const QString& key);

/**
 * @brief Раскладка содержимого плитки (шаг `V6a`): значок, область подписи и строки текста.
 *
 * Один источник вида для обоих путей рендера: раньше вид выбирался условиями «по ширине
 * плитки» и «по виду экрана» (нарушение правила единой схемы). Здесь решение только из
 * стиля и данных: `content`, `iconPosition`, `iconSize`, `textLines`, `textAlign`.
 */
struct TileLayout {
    QRectF icon;             ///< пустой — значка нет (`content: text` или значка нет в данных)
    QRectF text;             ///< область строк подписи
    QStringList lines;       ///< строки; последняя с многоточием, если текст не влез
    int textAlign = Qt::AlignHCenter | Qt::AlignVCenter;   ///< выравнивание строк (из стиля)
    int pixels = 0;          ///< размер шрифта из данных; 0 — подбор по rect решает вызывающий код
    int lineHeight = 0;      ///< высота строки для расстановки строк в области
};

/**
 * @brief Раскладка contents плитки по данным стиля.
 * @param rect плитка (прямоугольник ячейки)
 * @param style стиль ячейки после каскада
 * @param hasIcon есть ли значок в данных конфигурации для этой ячейки
 * @param text подпись ячейки
 * @param font шрифт подписи (размер уже выбран вызывающим кодом)
 * @return Значок и строки; значок и текст не пересекаются, текст не выходит за плитку.
 */
[[nodiscard]] TileLayout layoutTile(QRectF rect, const CellStyle& style, bool hasIcon,
                                    const QString& text, const QFont& font);

/**
 * @brief Имя группы шрифта для ячейки: `cell.font`, иначе по виду и id.
 * @return Пустая строка — имени нет (например, значок батареи).
 */
[[nodiscard]] QString fontGroup(const QJsonObject& cell);

/**
 * @brief Шрифт подписи ячейки.
 *
 * Прямые ключи решаются по уровням каскада (cell → screen.cell → tiles), затем группа
 * шрифта (`cell.font` — имя или объект → `screen.fonts[имя]` → `fonts[имя]`), затем
 * встроенный дефолт: размера нет (подобрать по rect), толщина — `bold`.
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

[[nodiscard]] bool migrateV1toV2(QJsonObject& remote);

} // namespace harmony::app::remoteSchema
