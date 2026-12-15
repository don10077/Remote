/**
 * @file tileLayoutTest.cpp
 * @brief Шаг `V6a`, `V6d` и `V6e`: раскладка содержимого плитки по данным стиля (план 10-visual-profile.md).
 *
 * Решения программы:
 * 1. `content` — `icon` | `text` | `icon-text` (дефолт `icon-text`); без значка в данных
 *    `icon` и `icon-text` решаются как `text`;
 * 2. `iconPosition` — `left` | `top` (дефолт `top`); `iconSize` — доля меньшей стороны
 *    плитки, значения 0.1…1.0 (диапазон — решение владельца 28.11), дефолт 0.45 для `top`
 *    и 0.35 для `left`; `textLines` — 1 или 2 (дефолт 2);
 * 3. значок сохраняет отношение картинки (решение владельца 28.11): доля задаёт высоту,
 *    ширина — высота × отношение файла, и если ширина не помещается, значок уменьшается,
 *    отношение сохраняется;
 * 4. размер шрифта — одно правило (шаг `V6e`): число из данных, иначе доля группы вида,
 *    иначе встроенный дефолт;
 * 5. слово вне списка значений и число вне диапазона — не значение: уровень пропускается;
 * 6. `textAlign`: дефолт `center`, `left` когда значок слева и он действительно показывается
 *    (решение владельца 29.11: текст плитки без значка — по центру); значение из данных
 *    главнее правила;
 * 7. значок и текст не пересекаются, текст не выходит за плитку; две строки забирают место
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

#include <algorithm>

using namespace harmony::app::remoteSchema;

namespace {

/// Эпсилон для сравнения вещественных высот: деление высоты строки на высоту блока
/// может дать 27.999999999999996 вместо 28.
constexpr qreal kEpsilon = 1e-9;

/// Плитка, на которой проверяются комбинации (план V6: 100×60).
const QRectF kTile(0, 0, 100, 60);

/// Подпись, которая в одну строку не влезает, но в две помещается.
const QString kTwoLineLabel = QStringLiteral("Watching TV tonight");

/// Подпись, которая не помещается и в две строки.
const QString kLongLabel = QStringLiteral("Watching television from the bedroom in the evening");

/// Значок есть в данных конфигурации (тип активности или значок экранной кнопки).
const bool kHasIcon = true;

/// Отношение сторон квадратной картинки значка.
constexpr qreal kSquare = 1.0;

QFont testFont(int pixels) {
    QFont font;
    font.setPixelSize(pixels);
    return font;
}

/// Меньшая сторона плитки — та, по которой берётся доля (план V6).
qreal smallerSide(const QRectF& rect) { return std::min(rect.width(), rect.height()); }

/// Раскладка плитки: `aspect` — отношение картинки значка, размер шрифта — по правилу стиля.
TileLayout draw(const QRectF& tile, const CellStyle& style, bool hasIcon, const QString& text,
                qreal aspect) {
    return layoutTile(tile, style, hasIcon, text, testFont(style.textPixels(smallerSide(tile))), aspect);
}

/// Уровень каскада с одним значением; `QJsonValue()` — значения на уровне нет.
QJsonObject level(const QString& key, const QJsonValue& value) {
    QJsonObject object;
    if (!value.isNull()) object[key] = value;
    return object;
}

/// Экран каскада: его `cell`.
QJsonObject screenWith(const QJsonObject& cellStyle) {
    QJsonObject screen;
    if (!cellStyle.isEmpty()) screen["cell"] = cellStyle;
    return screen;
}

/// Пульт каскада: его `tiles`.
QJsonObject remoteWith(const QJsonObject& tiles) {
    QJsonObject remote;
    if (!tiles.isEmpty()) remote["tiles"] = tiles;
    return remote;
}

/// Пульт с id модели — по нему каскад находит группу вида (шаг V6e).
QJsonObject remoteNamed(const QString& id) {
    return QJsonObject{{QStringLiteral("id"), id}};
}

/// Пересекаются ли два прямоугольника (общая граница — не пересечение).
bool overlaps(const QRectF& a, const QRectF& b) {
    const QRectF both = a.intersected(b);
    return both.isValid() && !both.isEmpty();
}

bool endsWithEllipsis(const QString& text) { return text.endsWith(QChar(0x2026)); }

/// Отношение ширины к высоте прямоугольника.
qreal aspectOf(const QRectF& rect) { return rect.height() > 0 ? rect.width() / rect.height() : 0.0; }

} // namespace

TEST(TileLayout, ContentTextShowsOnlyText) {
    const auto style = resolveCellStyle(level("content", QString("text")), QJsonObject(), QJsonObject());
    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);

    EXPECT_TRUE(layout.icon.isEmpty());
    EXPECT_FALSE(layout.text.isEmpty());
    EXPECT_FALSE(layout.lines.empty());
}

TEST(TileLayout, ContentIconWithoutIconDataDrawsText) {
    const auto style = resolveCellStyle(level("content", QString("icon")), QJsonObject(), QJsonObject());
    // Значка в данных нет: `icon` решается как `text` (план V6).
    const auto without = draw(kTile, style, false, kTwoLineLabel, kSquare);
    EXPECT_TRUE(without.icon.isEmpty());
    EXPECT_FALSE(without.lines.empty());

    // Значок есть — `icon` показывает только значок, подписи нет.
    const auto withIcon = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);
    EXPECT_FALSE(withIcon.icon.isEmpty());
    EXPECT_TRUE(withIcon.lines.empty());
}

TEST(TileLayout, IconOnTheLeftAndTextDoNotIntersect) {
    const auto style = resolveCellStyle(QJsonObject(), screenWith(level("iconPosition", QString("left"))),
                                        QJsonObject());
    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);

    EXPECT_EQ(style.iconPosition, QStringLiteral("left"));
    EXPECT_FALSE(layout.icon.isEmpty());
    EXPECT_FALSE(overlaps(layout.icon, layout.text));
    EXPECT_TRUE(kTile.contains(layout.icon));
    EXPECT_TRUE(kTile.contains(layout.text));
}

TEST(TileLayout, IconOnTheTopAndTextDoNotIntersect) {
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    EXPECT_EQ(style.iconPosition, QStringLiteral("top"));   // встроенный дефолт

    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);
    EXPECT_FALSE(layout.icon.isEmpty());
    EXPECT_FALSE(overlaps(layout.icon, layout.text));
    EXPECT_TRUE(kTile.contains(layout.icon));
    EXPECT_TRUE(kTile.contains(layout.text));
}

TEST(TileLayout, TextDoesNotGoOutsideTheTileForEveryCombination) {
    for (const char* content : {"icon", "text", "icon-text"}) {
        for (const char* position : {"left", "top"}) {
            const auto style = resolveCellStyle(level("content", QString(content)),
                                                screenWith(level("iconPosition", QString(position))),
                                                QJsonObject());
            const QFontMetricsF metrics(testFont(style.textPixels(smallerSide(kTile))));
            const auto layout = draw(kTile, style, kHasIcon, kLongLabel, 1.5);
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
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    const QFontMetricsF metrics(testFont(style.textPixels(smallerSide(kTile))));
    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);

    EXPECT_EQ(style.textLines, kDefaultTextLines);                  // встроенный дефолт
    ASSERT_GT(metrics.horizontalAdvance(kTwoLineLabel), layout.text.width());  // в одну не влезает
    ASSERT_EQ(layout.lines.size(), 2U);
    EXPECT_FALSE(endsWithEllipsis(layout.lines.back()));            // влезает целиком
    EXPECT_LE(static_cast<qreal>(layout.lines.size()) * layout.lineHeight, layout.text.height() + 1.0);
}

TEST(TileLayout, EllipsisWhenOnlyOneLineIsAllowed) {
    const auto style = resolveCellStyle(level("textLines", 1), QJsonObject(), QJsonObject());
    const QFontMetricsF metrics(testFont(style.textPixels(smallerSide(kTile))));
    const auto layout = draw(kTile, style, kHasIcon, kLongLabel, kSquare);

    EXPECT_EQ(style.textLines, 1);
    ASSERT_EQ(layout.lines.size(), 1U);
    EXPECT_GT(metrics.horizontalAdvance(kLongLabel), layout.text.width());
    EXPECT_TRUE(endsWithEllipsis(layout.lines.front()));
}

TEST(TileLayout, LinesDoNotExceedTheHeightOfTheTile) {
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    const auto layout = draw(kTile, style, kHasIcon, kLongLabel, kSquare);

    ASSERT_FALSE(layout.lines.empty());
    EXPECT_LE(static_cast<int>(layout.lines.size()) * layout.lineHeight, static_cast<int>(kTile.height()));
}

TEST(TileLayout, TwoLinesTakePlaceFromTheIcon) {
    // Две строки забирают место у значка; при одной строке значок получает долю стиля.
    const auto oneStyle = resolveCellStyle(level("textLines", 1), QJsonObject(), QJsonObject());
    const auto twoStyle = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject());
    const auto one = draw(kTile, oneStyle, kHasIcon, kTwoLineLabel, kSquare);
    const auto two = draw(kTile, twoStyle, kHasIcon, kTwoLineLabel, kSquare);

    ASSERT_FALSE(one.icon.isEmpty());
    ASSERT_FALSE(two.icon.isEmpty());
    EXPECT_GT(one.icon.height(), two.icon.height());   // значок уменьшен под две строки
}

TEST(TileLayout, IconKeepsTheAspectRatioOfThePicture) {
    // Решение владельца 28.11: значок не квадрат — он сохраняет отношение картинки.
    // Доля меньшей стороны задаёт высоту, ширина = высота × отношение файла.
    // Значок слева: строки не забирают место у значка, поэтому высота — ровно доля.
    const auto style = resolveCellStyle(level("iconSize", 0.5),
                                        screenWith(level("iconPosition", QString("left"))), QJsonObject());
    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, 1.5);

    ASSERT_FALSE(layout.icon.isEmpty());
    const qreal side = kTile.height() * 0.84;   // content: отступ 8% меньшей стороны
    EXPECT_NEAR(layout.icon.height(), side * 0.5, 1e-6);
    EXPECT_NEAR(aspectOf(layout.icon), 1.5, 1e-6);
    EXPECT_LE(layout.icon.width(), side + 1e-6);
}

TEST(TileLayout, IconIsSquareOnlyWhenThePictureIsSquare) {
    const auto style = resolveCellStyle(level("iconSize", 0.5),
                                        screenWith(level("iconPosition", QString("left"))), QJsonObject());
    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);

    ASSERT_FALSE(layout.icon.isEmpty());
    EXPECT_NEAR(aspectOf(layout.icon), 1.0, 1e-6);
}

TEST(TileLayout, IconShrinksToTheAvailableWidthAndKeepsTheAspectRatio) {
    // Высокая плитка: высота по доле не помещается по ширине, поэтому значок уменьшается,
    // и отношение картинки остаётся тем же.
    const QRectF tile(0, 0, 60, 100);
    const auto style = resolveCellStyle(level("content", QString("icon")),
                                        screenWith(level("iconSize", 1.0)), QJsonObject());
    const auto layout = draw(tile, style, kHasIcon, kTwoLineLabel, 2.0);

    ASSERT_FALSE(layout.icon.isEmpty());
    const qreal contentWidth = tile.width() * 0.84;   // отступ 8% меньшей стороны
    EXPECT_NEAR(layout.icon.width(), contentWidth, 1e-6);
    EXPECT_NEAR(aspectOf(layout.icon), 2.0, 1e-6);
    EXPECT_LE(layout.icon.height(), tile.height() * 0.84 + 1e-6);
    EXPECT_TRUE(tile.contains(layout.icon));
}

TEST(TileLayout, IconSizeOutsideTheRangeIsNotAValue) {
    // Диапазон 0.1…1.0 (решение владельца 28.11): 0.9 и 0.1 — значения.
    const auto byLevel = resolveCellStyle(level("iconSize", 1.2), screenWith(level("iconSize", 0.05)),
                                          remoteWith(level("iconSize", 0.9)));
    // cell — 1.2 вне диапазона, screen — 0.05 вне диапазона, работает уровень `tiles`.
    EXPECT_EQ(byLevel.iconSize.value_or(0.0), 0.9);

    // Число на границе диапазона — значение: 0.1 берется с уровня ячейки.
    EXPECT_EQ(resolveCellStyle(level("iconSize", 0.1), screenWith(level("iconSize", 0.9)),
                               QJsonObject()).iconSize.value_or(0.0), 0.1);

    // Нигде корректного числа нет — встроенный дефолт по положению значка.
    const auto top = resolveCellStyle(level("iconSize", 1.2), QJsonObject(), QJsonObject());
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

TEST(TileLayout, TextWithoutAnIconIsCenteredByDefault) {
    // Решение владельца 29.11: положение значка `left` выравнивает текст влево, только
    // когда значок действительно показывается; текст плитки без значка — по центру.
    const auto style = resolveCellStyle(level("iconPosition", QString("left")), QJsonObject(),
                                        QJsonObject(), false);
    EXPECT_EQ(style.textAlign, static_cast<int>(Qt::AlignHCenter | Qt::AlignVCenter));
}

TEST(TileLayout, ContentTextIsCenteredEvenWhenIconDataExists) {
    // «Только текст»: при `content: text` значок не показывается даже если картинка
    // в данных есть — текст по центру и с переносом, а не по левому краю группы.
    const auto style = resolveCellStyle(level("content", QString("text")), QJsonObject(),
                                        QJsonObject(), true);
    EXPECT_EQ(style.textAlign, static_cast<int>(Qt::AlignHCenter | Qt::AlignVCenter));
    EXPECT_EQ(style.textLines, kDefaultTextLines);

    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);
    EXPECT_TRUE(layout.icon.isEmpty()) << "content: text не рисует значок";
    EXPECT_FALSE(layout.lines.empty());
}

TEST(TileLayout, IconOnlyIsCenteredInTheTile) {
    // «Только картинка»: подписи нет — значок стоит по центру поля, а не у верхнего края.
    const auto style = resolveCellStyle(level("content", QString("icon")), QJsonObject(), QJsonObject());
    const auto layout = draw(kTile, style, kHasIcon, kTwoLineLabel, kSquare);

    ASSERT_FALSE(layout.icon.isEmpty());
    EXPECT_TRUE(layout.lines.empty()) << "у режима «только картинка» подписи нет";
    EXPECT_NEAR(layout.icon.center().x(), kTile.center().x(), kEpsilon);
    EXPECT_NEAR(layout.icon.center().y(), kTile.center().y(), kEpsilon);
}

TEST(TileLayout, TextWithoutIconIsCenteredVertically) {
    // «Только текст»: блок строк стоит по центру плитки — у края не остаётся пустого места.
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject(), false);
    const auto layout = draw(kTile, style, false, kTwoLineLabel, kSquare);

    ASSERT_FALSE(layout.lines.empty());
    EXPECT_NEAR(layout.text.center().y(), kTile.center().y(), kEpsilon);
}

TEST(TileLayout, TextWithAnIconOnTheLeftIsLeftAlignedByDefault) {
    // Измерено на One: значок 51×48 в строке 164×50, подпись сразу после значка.
    const auto style = resolveCellStyle(level("iconPosition", QString("left")), QJsonObject(),
                                        QJsonObject(), true);
    EXPECT_EQ(style.textAlign, static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter));
}

TEST(TileLayout, TextAlignFromDataWinsForTextWithoutAnIcon) {
    const auto style = resolveCellStyle(level("textAlign", QString("right")), QJsonObject(),
                                        QJsonObject(), false);
    EXPECT_EQ(style.textAlign, static_cast<int>(Qt::AlignRight | Qt::AlignVCenter));
}

TEST(TileLayout, ExactlyTwoLinesFitWhenHeightIsTwoLineHeights) {
    // Размер шрифта берётся из данных, чтобы высота плитки была кратна высоте строки:
    // правило доли зависит от размера плитки, поэтому здесь число задаёт ячейка.
    const auto style = resolveCellStyle(level("textSize", 12), QJsonObject(), QJsonObject());
    const int lineHeight = static_cast<int>(QFontMetricsF(testFont(12)).height());
    ASSERT_GT(lineHeight, 0);

    // Ширина больше высоты: отступ и зазор берутся по меньшей стороне, поэтому свободное
    // место для строк равно 0.80 высоты плитки. Высота плитки — ровно 2.5 высоты строки,
    // то есть место для двух строк. Свободная высота при этом получается как
    // 27.999999999999996, и без эпсилон деление дало бы одну строку.
    const QRectF tile(0, 0, 100, 2.5 * lineHeight);
    const auto layout = draw(tile, style, kHasIcon, kTwoLineLabel, kSquare);

    ASSERT_FALSE(layout.lines.empty());
    EXPECT_EQ(static_cast<int>(layout.lines.size()), 2) << "строки: " << layout.lines.size();
    EXPECT_LE(static_cast<qreal>(layout.lines.size()) * layout.lineHeight, layout.text.height() + kEpsilon);
}

TEST(TileLayout, LayoutTakesTheFontSizeFromTheStyleWhenItIsGiven) {
    const auto style = resolveCellStyle(level("textSize", 14), QJsonObject(), QJsonObject());
    const auto layout = draw(kTile, style, false, kTwoLineLabel, kSquare);

    EXPECT_EQ(layout.pixels, 14);
    EXPECT_EQ(layout.lineHeight, static_cast<int>(QFontMetricsF(testFont(14)).height()));
}

TEST(TileLayout, LayoutUsesTheGroupRatioForTheFontSize) {
    // Шаг `V6e`: правило размера шрифта одно — доля меньшей стороны плитки по группе вида.
    // Плитка 100×60, доля группы 600 равна 0.25 → 15 px.
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), remoteNamed(QStringLiteral("650")));
    const auto layout = draw(kTile, style, false, kTwoLineLabel, kSquare);

    EXPECT_EQ(style.content, QStringLiteral("text"));      // группа 600: значка нет
    EXPECT_EQ(layout.pixels, 15);

    // Число из данных главнее правила группы.
    const auto given = resolveCellStyle(level("textSize", 14), QJsonObject(), remoteNamed(QStringLiteral("650")));
    EXPECT_EQ(draw(kTile, given, false, kTwoLineLabel, kSquare).pixels, 14);

    // Модели вне групп — встроенная доля (решение программы, не измерение): 0.22 → 13 px.
    EXPECT_EQ(draw(kTile, resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()),
                   false, kTwoLineLabel, kSquare).pixels, 13);
}
