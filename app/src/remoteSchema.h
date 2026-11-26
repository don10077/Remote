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
#include <QJsonArray>
#include <QJsonObject>
#include <QRectF>
#include <QString>

#include <optional>

namespace harmony::app::remoteSchema {

/// Встроенный дефолт стиля ячейки (шаг U8: это значения из `remoteViewPaint.cpp`).
inline const QColor kDefaultTileColour("#0b3442");
inline const QColor kDefaultBorderColour("#ffffff");
inline const QColor kDefaultTextColour("#ffffff");
inline const QString kDefaultImageFit = QStringLiteral("stretch");
inline const qreal kDefaultRadius = 6.0;

/// Значения `align` и `textWeight` — только эти слова; остальные не являются значением.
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
    int align = Qt::AlignHCenter | Qt::AlignVCenter;   ///< "left" | "center" | "right"
    std::optional<int> textSize;                       ///< px; нет — размер подбирается по rect
    bool bold = true;                                  ///< `textWeight`: "normal" | "bold"

    /// Картинка главнее заливки: если на любом уровне есть `image`, плитка рисуется картинкой.
    [[nodiscard]] bool hasImage() const { return !image.isEmpty(); }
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
 * @brief Перевод описания пульта со схемы v1 на v2 (`zoneEditor:C5`).
 *
 * Идемпотентна: для v2 возвращает false и не меняет объект.
 * @return true, если что-то изменилось.
 */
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
