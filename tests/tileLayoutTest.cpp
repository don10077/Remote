/**
 * @file tileLayoutTest.cpp
 * @brief Шаг `V6a`: раскладка содержимого плитки по данным стиля (план 10-visual-profile.md).
 *
 * Решения программы:
 * 1. `content` — `icon` | `text` | `icon-text` (дефолт `icon-text`); без значка в данных
 *    `icon` и `icon-text` решаются как `text`;
 * 2. `iconPosition` — `left` | `top` (дефолт `top`); `iconSize` — доля меньшей стороны
 *    плитки (значок квадратный), значения 0.2…0.8, дефолт 0.45 для `top` и 0.35 для `left`;
 *    `textLines` — 1 или 2 (дефолт 2);
 * 3. слово вне списка значений и число вне диапазона — не значение: уровень пропускается;
 * 4. `textAlign`: дефолт `center`, `left` когда значок слева; значение из данных главнее правила;
 * 5. значок и текст не пересекаются, текст не выходит за плитку; две строки забирают место
 *    у значка; при `textLines: 1` не влезло — многоточие в последней строке.
 *
 * Тесты в GUI-цели: строки считаются по метрикам шрифта, `QT_QPA_PLATFORM=offscreen`.
 */

#include "../app/src/remoteSchema.h"

#include <QFont>
#include <QFontMetricsF>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QRectF>
#include <gtest/gtest.h>

using namespace harmony::app::remoteSchema;

namespace {

/// Эпсилон для сравнения вещественных высот: деление высоты строки на высоту блока
/// может дать 27.999999999999996 вместо 28.
constexpr qreal kEpsilon = 1e-9;

/// Плитка, на которой проверяются комбинации (план V6: 100×60).
const QRectF kTile(0, 0, 100, 60);

/// Подпись, которая в одну строку не влезает, но в две помещается.
const QString kTwoLineLabel = QStringLiteral("Watch TV from the bedroom");

/// Подпись, которая не помещается и в две строки.
const QString kLongLabel = QStringLiteral("Watching television from the bedroom in the evening");

/// Значок есть в данных конфигурации (тип активности или значок экранной кнопки).
const bool kHasIcon = true;

QFont testFont(int pixels) {
    QFont font;
    font.setPixelSize(pixels);
    return font;
}

/// Уровень каскада с одним значением; `QJsonValue()` — значения на уровне нет.
QJsonObject level(const QString& key, const QJsonValue& value) {
    QJsonObject object;
    if (!value.isNull()) object[key] = value;
    return object;
}

QJsonObject screenWith(const QJsonObject& cellStyle) {
    QJsonObject screen;
    if (!cellStyle.isEmpty()) screen["cell"] = cellStyle;
    return screen;
}

QJsonObject remoteWith(const QJsonObject& tiles) {
    QJsonObject remote;
    if (!tiles.isEmpty()) remote["tiles"] = tiles;
    return remote;
}

/// Пересекаются ли два прямоугольника (общая граница — не пересечение).
bool overlaps(const QRectF& a, const QRectF& b) {
    const QRectF both = a.intersected(b);
    return both.isValid() && !both.isEmpty();
}

bool endsWithEllipsis(const QString& text) { return text.endsWith(QChar(0x2026)); }

} // namespace

TEST(TileLayout, ContentTextShowsOnlyText) {
    const auto style = resolveCellStyle(level("content", QString("text")), QJsonObject(), QJsonObject());
    const auto layout = layoutTile(kTile, style, kHasIcon, kTwoLineLabel, testFont(12));

    EXPECT_TRUE(layout.icon.isEmpty());
    EXPECT_FALSE(layout.text.isEmpty());
    EXPECT_FALSE(layout.lines.empty());
}

TEST(TileLayout, ContentIconWithoutIconDataDrawsText) {
    const auto style = resolveCellStyle(level("content", QString("icon")), QJsonObject(), QJsonObject());
    // Значка в данных нет: `icon` решается как `text` (план V6).
    const auto without = layoutTile(kTile, style, false, kTwoLineLabel, testFont(12));
    EXPECT_TRUE(without.icon.isEmpty());
    EXPECT_FALSE(without.lines.empty());

    // Значок есть — `icon` показывает только значок, подписи нет.
    const auto withIcon = layoutTile(kTile, style, kHasIcon, kTwoLineLabel, testFont(12));
    EXPECT_FALSE(withIcon.icon.isEmpty());
    EXPECT_TRUE(withIcon.lines.empty());
}

TEST(TileLayout, IconOnTheLeftAndTextDoNotIntersect) {
    const auto style = resolveCellStyle(QJsonObject(), screenWith(level("iconPosition", QString("left"))),
                                        QJsonObject());
    const auto layout = layoutTile(kTile, style, kHasIcon, kTwoLineLabel, testFont(12));

    EXPECT_EQ(style.iconPosition, QStringLiteral("left"));
    EXPECT_FALSE(layout.icon.isEmpty());
    EXPECT_FALSE(overlaps(layout.icon, layout.text));
    EXPECT_TRUE(kTile.contains(layout.icon));
    EXPECT_TRUE(kTile.contains(layout.text));
}

TEST(TileLayout, IconOnTheTopAndTextDoNotIntersect) {
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    EXPECT_EQ(style.iconPosition, QStringLiteral("top"));   // встроенный дефолт

    const auto layout = layoutTile(kTile, style, kHasIcon, kTwoLineLabel, testFont(12));
    EXPECT_FALSE(layout.icon.isEmpty());
    EXPECT_FALSE(overlaps(layout.icon, layout.text));
    EXPECT_TRUE(kTile.contains(layout.icon));
    EXPECT_TRUE(kTile.contains(layout.text));
}

TEST(TileLayout, TextDoesNotGoOutsideTheTileForEveryCombination) {
    const QFont font = testFont(12);
    const QFontMetricsF metrics(font);

    for (const char* content : {"icon", "text", "icon-text"}) {
        for (const char* position : {"left", "top"}) {
            const auto style = resolveCellStyle(level("content", QString(content)),
                                                screenWith(level("iconPosition", QString(position))),
                                                QJsonObject());
            const auto layout = layoutTile(kTile, style, kHasIcon, kLongLabel, font);
            if (layout.lines.empty()) continue;

            EXPECT_TRUE(kTile.contains(layout.text)) << content << " " << position;
            EXPECT_TRUE(kTile.contains(layout.icon) || layout.icon.isEmpty())
                << content << " " << position;
            for (const auto& line : layout.lines) {
                EXPECT_LE(metrics.horizontalAdvance(line), layout.text.width() + 1.0)
                    << content << " " << position << ": " << line.toStdString();
            }
        }
    }
}

TEST(TileLayout, LongLabelGivesTwoLinesByDefault) {
    const QFont font = testFont(12);
    const QFontMetricsF metrics(font);
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    const auto layout = layoutTile(kTile, style, kHasIcon, kTwoLineLabel, font);

    EXPECT_EQ(style.textLines, kDefaultTextLines);                  // встроенный дефолт
    ASSERT_GT(metrics.horizontalAdvance(kTwoLineLabel), layout.text.width());  // в одну не влезает
    ASSERT_EQ(layout.lines.size(), 2U);
    EXPECT_FALSE(endsWithEllipsis(layout.lines.back()));            // влезает целиком
    EXPECT_LE(static_cast<qreal>(layout.lines.size()) * layout.lineHeight, layout.text.height() + 1.0);
}

TEST(TileLayout, EllipsisWhenOnlyOneLineIsAllowed) {
    const QFont font = testFont(12);
    const QFontMetricsF metrics(font);
    const auto style = resolveCellStyle(level("textLines", 1), QJsonObject(), QJsonObject());
    const auto layout = layoutTile(kTile, style, kHasIcon, kLongLabel, font);

    EXPECT_EQ(style.textLines, 1);
    ASSERT_EQ(layout.lines.size(), 1U);
    EXPECT_GT(metrics.horizontalAdvance(kLongLabel), layout.text.width());
    EXPECT_TRUE(endsWithEllipsis(layout.lines.front()));
}

TEST(TileLayout, LinesDoNotExceedTheHeightOfTheTile) {
    const QFont font = testFont(12);
    const auto layout = layoutTile(kTile, resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()),
                                   kHasIcon, kLongLabel, font);

    ASSERT_FALSE(layout.lines.empty());
    EXPECT_LE(static_cast<int>(layout.lines.size()) * layout.lineHeight, static_cast<int>(kTile.height()));
}

TEST(TileLayout, TwoLinesTakePlaceFromTheIcon) {
    // Две строки забирают место у значка; при одной строке значок получает долю стиля.
    const QFont font = testFont(12);
    const auto one = layoutTile(kTile, resolveCellStyle(level("textLines", 1), QJsonObject(), QJsonObject()),
                                kHasIcon, kTwoLineLabel, font);
    const auto two = layoutTile(kTile, resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()),
                                kHasIcon, kTwoLineLabel, font);

    ASSERT_FALSE(one.icon.isEmpty());
    ASSERT_FALSE(two.icon.isEmpty());
    EXPECT_GT(one.icon.height(), two.icon.height());   // значок уменьшен под две строки
}

TEST(TileLayout, IconSizeOutsideTheRangeIsNotAValue) {
    const auto byLevel = resolveCellStyle(level("iconSize", 0.9), screenWith(level("iconSize", 0.1)),
                                          remoteWith(level("iconSize", 0.5)));
    // 0.9 и 0.1 вне 0.2…0.8 — не значения; работает уровень с корректным числом.
    EXPECT_EQ(byLevel.iconSize.value_or(0.0), 0.5);

    // Нигде корректного числа нет — встроенный дефолт по положению значка.
    const auto top = resolveCellStyle(level("iconSize", 0.9), QJsonObject(), QJsonObject());
    EXPECT_FALSE(top.iconSize.has_value());
    EXPECT_EQ(top.iconSizeFor(), kDefaultIconSizeTop);

    const auto left = resolveCellStyle(level("iconPosition", QString("left")), QJsonObject(), QJsonObject());
    EXPECT_EQ(left.iconSizeFor(), kDefaultIconSizeLeft);
}

TEST(TileLayout, WordsOutsideTheListsAreNotValues) {
    const auto style = resolveCellStyle(level("content", QString("both")),
                                        screenWith(level("iconPosition", QString("bottom"))),
                                        remoteWith(level("textLines", 3)));

    EXPECT_EQ(style.content, kContentIconText);
    EXPECT_EQ(style.iconPosition, kIconTop);
    EXPECT_EQ(style.textLines, kDefaultTextLines);
}

TEST(TileLayout, ContentKeysFollowTheCascade) {
    const auto cell = level("content", QString("icon"));
    const auto screen = screenWith(level("content", QString("text")));
    const auto remote = remoteWith(level("content", QString("icon-text")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).content, QStringLiteral("icon"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).content, QStringLiteral("text"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).content, QStringLiteral("icon-text"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).content, kContentIconText);

    // Тот же порядок у `iconPosition`: значение ячейки главнее, иначе дефолт `top`.
    EXPECT_EQ(resolveCellStyle(level("iconPosition", QString("left")), screen, remote).iconPosition,
              QStringLiteral("left"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screenWith(level("iconPosition", QString("left"))), remote)
                  .iconPosition, QStringLiteral("left"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).iconPosition, kIconTop);
}

TEST(TileLayout, AlignDefaultsToLeftWhenTheIconIsOnTheLeft) {
    const auto left = resolveCellStyle(level("iconPosition", QString("left")), QJsonObject(), QJsonObject());
    EXPECT_EQ(left.textAlign, static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter));

    const auto top = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    EXPECT_EQ(top.textAlign, static_cast<int>(Qt::AlignHCenter | Qt::AlignVCenter));

    // Значение из данных главнее правила.
    const auto given = resolveCellStyle(level("textAlign", QString("right")),
                                        screenWith(level("iconPosition", QString("left"))), QJsonObject());
    EXPECT_EQ(given.textAlign, static_cast<int>(Qt::AlignRight | Qt::AlignVCenter));
}

TEST(TileLayout, ExactlyTwoLinesFitWhenHeightIsTwoLineHeights) {
    const QFont font = testFont(12);
    const QFontMetricsF metrics(font);
    const int lineHeight = static_cast<int>(metrics.height());
    ASSERT_GT(lineHeight, 0);

    // Ширина больше высоты: отступ и зазор берутся по меньшей стороне, поэтому свободное
    // место для строк равно 0.80 высоты плитки. Высота плитки — ровно 2.5 высоты строки,
    // то есть место для двух строк. Свободная высота при этом получается как
    // 27.999999999999996, и без эпсилон деление дало бы одну строку.
    const QRectF tile(0, 0, 100, 2.5 * lineHeight);
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    const auto layout = layoutTile(tile, style, kHasIcon, kTwoLineLabel, font);

    ASSERT_FALSE(layout.lines.empty());
    EXPECT_EQ(static_cast<int>(layout.lines.size()), 2) << "строки: " << layout.lines.size();
    EXPECT_LE(static_cast<qreal>(layout.lines.size()) * layout.lineHeight, layout.text.height() + kEpsilon);
}

TEST(TileLayout, LayoutTakesTheFontSizeFromTheStyleWhenItIsGiven) {
    const auto style = resolveCellStyle(level("textSize", 14), QJsonObject(), QJsonObject());
    const auto layout = layoutTile(kTile, style, false, kTwoLineLabel, testFont(14));

    EXPECT_EQ(layout.pixels, 14);
    EXPECT_EQ(layout.lineHeight, static_cast<int>(QFontMetricsF(testFont(14)).height()));

    // Без числа решения нет: «подобрать по rect» остаётся за вызывающим кодом (правило 9).
    const auto none = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    EXPECT_FALSE(none.textSize.has_value());
    EXPECT_EQ(layoutTile(kTile, none, false, kTwoLineLabel, testFont(12)).pixels, 0);
}

