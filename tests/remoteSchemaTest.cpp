/**
 * @file remoteSchemaTest.cpp
 * @brief U8 (`zoneEditor:C3`), этап А: каскад стиля ячейки экрана.
 *
 * Решения программы:
 * 1. значение каждого ключа берётся с первого уровня, где оно есть:
 *    ячейка → `cell` экрана → `tiles` пульта → встроенный дефолт;
 * 2. `text` схемы v1 читается как `textColor`, если `textColor` нет;
 * 3. пустая строка, `null`, некорректный цвет и слово не из списка значений — «не задано»,
 *    уровень пропускается;
 * 4. картинка ячейки главнее заливки экрана: если на любом уровне есть `image`, плитка
 *    рисуется картинкой;
 * 5. у `textSize` встроенного значения нет: отсутствие числа — решение «подобрать размер
 *    по rect», как делает рендер сегодня.
 *
 * До кода тесты красные: заглушка `remoteSchema.cpp` возвращает только встроенный дефолт.
 */

#include "../app/src/remoteSchema.h"
#include "../app/src/remoteResources.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <gtest/gtest.h>

#include <string>

using namespace harmony::app::remoteSchema;

namespace {

/// Уровень каскада: объект с одним значением. `QJsonValue()` — значения на этом уровне нет.
QJsonObject level(const QString& key, const QJsonValue& value) {
    QJsonObject object;
    if (!value.isNull()) object[key] = value;
    return object;
}

/// Экран каскада: его `cell`; без стиля экрана — пустой объект.
QJsonObject screenWith(const QJsonObject& cellStyle) {
    QJsonObject screen;
    if (!cellStyle.isEmpty()) screen["cell"] = cellStyle;
    return screen;
}

/// Пульт каскада: его `tiles`; без дефолта пульта — пустой объект.
QJsonObject remoteWith(const QJsonObject& tiles) {
    QJsonObject remote;
    if (!tiles.isEmpty()) remote["tiles"] = tiles;
    return remote;
}

std::string text(const QString& value) { return value.toStdString(); }

} // namespace

TEST(RemoteSchema, TilesShareOneStylePerScreenAndIgnoreLegacyOverrides) {
    const auto remote = remoteWith({{"textSize", 12}, {"color", "#112233"}});
    const auto screen = screenWith({{"textSize", 18}, {"color", "#445566"}, {"textWeight", "normal"},
                                    {"textColor", "#ffffff"}, {"content", "text"}, {"radius", 3}});
    const auto other = screenWith({{"textSize", 14}});
    const QJsonObject first{{"kind", "ScreenSlot"}, {"id", "A"}, {"textSize", 30}, {"color", "#ff0000"},
                            {"image", "old.png"}, {"textWeight", "bold"}, {"content", "icon"}, {"radius", 10}};
    const QJsonObject second{{"kind", "ScreenSlot"}, {"id", "B"}, {"textColor", "#000000"}};
    for (const auto& slot : {first, second}) {
        const auto style = resolveCellStyle(slot, screen, remote);
        EXPECT_EQ(style.textSize, 18);
        EXPECT_FALSE(style.bold);
        EXPECT_EQ(style.color, QColor("#445566"));
        EXPECT_EQ(style.textColor, QColor("#ffffff"));
        EXPECT_EQ(style.content, "text");
        EXPECT_EQ(style.radius, 3);
        EXPECT_TRUE(style.image.isEmpty());
        EXPECT_EQ(styleLevel(slot, screen, remote, "textSize"), "screen");
        EXPECT_EQ(resolveFont(slot, other, remote).size, 14);
        EXPECT_EQ(resolveCellStyle(slot, other, remote).color, QColor("#112233"));
        EXPECT_EQ(resolveFont(slot, {}, remote).size, 12);
    }
    const QJsonObject label{{"kind", "ScreenLabel"}, {"textSize", 20}};
    EXPECT_EQ(resolveFont(label, screen, remote).size, 20);
    EXPECT_FALSE(resolveFont(QJsonObject{{"kind", "ScreenLabel"}}, screen, remote).size.has_value());
}

TEST(RemoteSchema, FillColourIsTakenFromTheFirstLevelThatHasIt) {
    const auto cell = level("color", QString("#111111"));
    const auto screen = screenWith(level("color", QString("#222222")));
    const auto remote = remoteWith(level("color", QString("#333333")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).color, QColor("#111111"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).color, QColor("#222222"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).color, QColor("#333333"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).color, kDefaultTileColour);
}

TEST(RemoteSchema, BorderIsTakenFromTheFirstLevelThatHasIt) {
    const auto cell = level("border", QString("#111111"));
    const auto screen = screenWith(level("border", QString("#222222")));
    const auto remote = remoteWith(level("border", QString("#333333")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).border, QColor("#111111"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).border, QColor("#222222"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).border, QColor("#333333"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).border, kDefaultBorderColour);
}

TEST(RemoteSchema, TextColourIsTakenFromTheFirstLevelAndV1TextIsItsFallback) {
    // Тот же каскад по цвету подписи.
    const auto cell = level("textColor", QString("#111111"));
    const auto screen = screenWith(level("textColor", QString("#222222")));
    const auto remote = remoteWith(level("textColor", QString("#333333")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).textColor, QColor("#111111"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).textColor, QColor("#222222"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).textColor, QColor("#333333"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).textColor, kDefaultTextColour);

    // `text` схемы v1 — тот же ключ, когда `textColor` нет.
    EXPECT_EQ(resolveCellStyle(level("text", QString("#111111")), screen, remote).textColor,
              QColor("#111111")) << "v1: text ячейки должен читаться цветом подписи";
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screenWith(level("text", QString("#222222"))), remote).textColor,
              QColor("#222222")) << "v1: text экрана должен читаться цветом подписи";
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remoteWith(level("text", QString("#333333")))).textColor,
              QColor("#333333")) << "v1: text пультов должен читаться цветом подписи";
    // Значение нового имени на том же уровне главнее v1-имени.
    EXPECT_EQ(resolveCellStyle(level("textColor", QString("#111111")), screenWith(level("text", QString("#222222"))),
                               remoteWith(level("text", QString("#333333")))).textColor, QColor("#111111"));
    // Порядок уровней решает: v1-имя ячейки главнее нового имени экрана.
    EXPECT_EQ(resolveCellStyle(level("text", QString("#111111")), screenWith(level("textColor", QString("#222222"))),
                               remoteWith(level("text", QString("#333333")))).textColor, QColor("#111111"))
        << "каскад идёт по уровням, а не по именам ключей";
}

TEST(RemoteSchema, ImageIsTakenFromTheFirstLevelThatHasIt) {
    const auto cell = level("image", QString("sprites/a.png"));
    const auto screen = screenWith(level("image", QString("sprites/b.png")));
    const auto remote = remoteWith(level("image", QString("sprites/c.png")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).image, QString("sprites/a.png"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).image, QString("sprites/b.png"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).image, QString("sprites/c.png"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).image, QString());
}

TEST(RemoteSchema, CellImageWinsOverTheScreenFill) {
    // Ячейка с картинкой рисуется картинкой, хотя заливка взята с уровня экрана.
    const auto screen = screenWith(level("color", QString("#222222")));
    const auto style = resolveCellStyle(level("image", QString("sprites/a.png")), screen, QJsonObject());
    EXPECT_TRUE(style.hasImage()) << "картинка ячейки должна быть главнее заливки экрана";
    EXPECT_EQ(style.image, QString("sprites/a.png"));
    EXPECT_EQ(style.color, QColor("#222222")) << "цвет решается своим каскадом и не теряется";

    // Если картинки нет ни на одном уровне — плитка рисуется заливкой.
    EXPECT_FALSE(resolveCellStyle(QJsonObject(), screen, QJsonObject()).hasImage());

    // Картинка с уровня экрана тоже берется, когда у ячейки её нет.
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screenWith(level("image", QString("sprites/b.png"))),
                               QJsonObject()).image, QString("sprites/b.png"));
}

TEST(RemoteSchema, ImageFitIsTakenFromTheFirstLevelAndDefaultsToStretch) {
    const auto cell = level("imageFit", QString("contain"));
    const auto screen = screenWith(level("imageFit", QString("cover")));
    const auto remote = remoteWith(level("imageFit", QString("contain")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).imageFit, QString("contain"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).imageFit, QString("cover"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).imageFit, QString("contain"));
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).imageFit, kDefaultImageFit);
}

TEST(RemoteSchema, RadiusIsTakenFromTheFirstLevelAndDefaultsToSix) {
    const auto cell = level("radius", 4.0);
    const auto screen = screenWith(level("radius", 8.0));
    const auto remote = remoteWith(level("radius", 10.0));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).radius, 4.0);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).radius, 8.0);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).radius, 10.0);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).radius, kDefaultRadius);
}

TEST(RemoteSchema, ShadowIsTakenFromTheFirstLevelAndDefaultsToFalse) {
    const auto cell = level("shadow", true);
    const auto screen = screenWith(level("shadow", true));
    const auto remote = remoteWith(level("shadow", true));

    EXPECT_TRUE(resolveCellStyle(cell, screen, remote).shadow);
    EXPECT_TRUE(resolveCellStyle(QJsonObject(), screen, remote).shadow);
    EXPECT_TRUE(resolveCellStyle(QJsonObject(), QJsonObject(), remote).shadow);
    EXPECT_FALSE(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).shadow);

    // `false` на уровне — тоже значение: оно важнее `true` с уровня ниже.
    EXPECT_FALSE(resolveCellStyle(level("shadow", false), screenWith(level("shadow", true)),
                                  remoteWith(level("shadow", true))).shadow);
    EXPECT_FALSE(resolveCellStyle(QJsonObject(), screenWith(level("shadow", false)),
                                  remoteWith(level("shadow", true))).shadow);
}

TEST(RemoteSchema, TextAlignIsTakenFromTheFirstLevelAndDefaultsToCenter) {
    const auto cell = level("textAlign", kAlignLeft);
    const auto screen = screenWith(level("textAlign", kAlignRight));
    const auto remote = remoteWith(level("textAlign", kAlignLeft));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).textAlign, Qt::AlignLeft | Qt::AlignVCenter);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).textAlign, Qt::AlignRight | Qt::AlignVCenter);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).textAlign, Qt::AlignLeft | Qt::AlignVCenter);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).textAlign,
              Qt::AlignHCenter | Qt::AlignVCenter);
}

TEST(RemoteSchema, GroupTextStylesYieldToCenterAndWrapForTilesWithoutIcon) {
    // Группа 900 записана для плиток «значок+текст»: влево и одна строка.
    const auto remote = QJsonObject{{"id", "900"}};
    const auto withIcon = resolveCellStyle(QJsonObject(), QJsonObject(), remote, true);
    EXPECT_EQ(withIcon.textAlign, Qt::AlignLeft | Qt::AlignVCenter);
    EXPECT_EQ(withIcon.textLines, 1);

    // Плитка без значка: по центру и с переносом — группа не прижимает подпись
    // (решение владельца 08.12); прямые ключи уровня ячейки остаются главнее.
    const auto withoutIcon = resolveCellStyle(QJsonObject(), QJsonObject(), remote, false);
    EXPECT_EQ(withoutIcon.textAlign, Qt::AlignHCenter | Qt::AlignVCenter);
    EXPECT_EQ(withoutIcon.textLines, kDefaultTextLines);
    EXPECT_EQ(resolveCellStyle(level("textAlign", kAlignLeft), QJsonObject(), remote, false).textAlign,
              Qt::AlignLeft | Qt::AlignVCenter);
}

TEST(RemoteSchema, TextWeightIsTakenFromTheFirstLevelAndDefaultsToBold) {
    const auto cell = level("textWeight", kWeightNormal);
    const auto screen = screenWith(level("textWeight", kWeightBold));
    const auto remote = remoteWith(level("textWeight", kWeightNormal));

    EXPECT_FALSE(resolveCellStyle(cell, screen, remote).bold);
    EXPECT_TRUE(resolveCellStyle(QJsonObject(), screen, remote).bold);
    EXPECT_FALSE(resolveCellStyle(QJsonObject(), QJsonObject(), remote).bold);
    EXPECT_TRUE(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).bold);
}

TEST(RemoteSchema, TextSizeHasNoBuiltInValueAndMeansFitByRect) {
    const auto cell = level("textSize", 15.0);
    const auto screen = screenWith(level("textSize", 13.0));
    const auto remote = remoteWith(level("textSize", 12.0));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).textSize, 15);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), screen, remote).textSize, 13);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), remote).textSize, 12);
    // Встроенного числа нет: отсутствие значения — решение «подобрать по rect»,
    // поэтому здесь нет и выдуманного дефолта (правило 9).
    EXPECT_FALSE(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).textSize.has_value());
}

TEST(RemoteSchema, EmptyStringAndNullAreNotValues) {
    const auto cell = level("image", QString());
    const auto screen = screenWith(level("image", QJsonValue()));
    const auto remote = remoteWith(level("image", QString("sprites/c.png")));

    EXPECT_EQ(resolveCellStyle(cell, screen, remote).image, QString("sprites/c.png"))
        << "пустая строка и null не являются значением";

    // Пустая строка цвета — тоже не значение: уровень пропускается.
    EXPECT_EQ(resolveCellStyle(level("color", QString()), screenWith(level("color", QString("#222222"))),
                               remoteWith(level("color", QString("#333333")))).color, QColor("#222222"));

    // Пустые слова textAlign и textWeight — не значения.
    EXPECT_EQ(resolveCellStyle(level("textAlign", QString()), screenWith(level("textAlign", kAlignRight)),
                               QJsonObject()).textAlign, Qt::AlignRight | Qt::AlignVCenter);
    EXPECT_TRUE(resolveCellStyle(level("textWeight", QString()), screenWith(level("textWeight", kWeightNormal)),
                                 QJsonObject()).bold == false)
        << "пустая строка веса не должна перекрывать значение уровня экрана";
}

TEST(RemoteSchema, ValueNotFromTheListOfAllowedIsNotAValue) {
    const auto screen = screenWith(QJsonObject());
    const auto remote = remoteWith(QJsonObject());

    EXPECT_EQ(resolveCellStyle(level("textAlign", QString("middle")), screen, remote).textAlign,
              Qt::AlignHCenter | Qt::AlignVCenter) << text("middle") << " — не значение textAlign";
    EXPECT_TRUE(resolveCellStyle(level("textWeight", QString("heavy")), screen, remote).bold)
        << "heavy — не значение textWeight";
    EXPECT_EQ(resolveCellStyle(level("color", QString("not-a-colour")), screen, remote).color,
              kDefaultTileColour) << "некорректный цвет не является значением";
    EXPECT_FALSE(resolveCellStyle(level("textSize", QString("13")), screen, remote).textSize.has_value())
        << "число как строка не является значением textSize";
    EXPECT_EQ(resolveCellStyle(level("radius", QString("6")), screen, remote).radius, kDefaultRadius)
        << "число как строка не является значением radius";
    EXPECT_FALSE(resolveCellStyle(level("shadow", QString("true")), screen, remote).shadow)
        << "строка не является значением shadow";
    EXPECT_EQ(resolveCellStyle(level("imageFit", QString("tille")), screen, remote).imageFit, kDefaultImageFit)
        << text("tille") << " — не значение imageFit";
}

namespace {

/// Ячейка с видом и id — по ним решается имя группы шрифта.
QJsonObject cellOf(const QString& kind, const QString& id, const QJsonObject& style = {}) {
    QJsonObject cell = style;
    cell["kind"] = kind;
    cell["id"] = id;
    return cell;
}

/// Группа шрифтов уровня экрана или пульта: `screen.fonts` / `remote.fonts`.
QJsonObject screenWithFonts(const QString& name, const QJsonObject& font) {
    QJsonObject screen;
    screen["fonts"] = QJsonObject{{name, font}};
    return screen;
}

/// Один шрифт пульта: `fonts` — объект `{size, weight}` (решение владельца 29.11).
QJsonObject remoteWithOneFont(int size, const QString& weight) {
    return QJsonObject{{"fonts", QJsonObject{{"size", size}, {"weight", weight}}}};
}

} // namespace

// Решение владельца 29.11: один шрифт на весь текст пульта — заголовок, служебные
// надписи (часы, страницы), подписи у экрана и плитки. Ролей в интерфейсе больше нет.
TEST(RemoteSchema, OneFontAppliesToEveryCell) {
    const auto remote = remoteWithOneFont(16, kWeightNormal);
    for (const auto& cell : {cellOf("ScreenLabel", "Title"), cellOf("ScreenLabel", "Clock"),
                             cellOf("ScreenSlot", "Slot1"), cellOf("ScreenKey", "Settings")}) {
        const auto font = resolveFont(cell, QJsonObject(), remote);
        ASSERT_TRUE(font.size.has_value());
        EXPECT_EQ(*font.size, 16);
        EXPECT_FALSE(font.bold);
    }
}

TEST(RemoteSchema, DirectTextSizeAndWeightWinOverTheOneFont) {
    const auto remote = remoteWithOneFont(16, kWeightNormal);

    EXPECT_EQ(resolveFont(level("textSize", 20.0), QJsonObject(), remote).size, 20)
        << "прямой ключ ячейки главнее одного шрифта";
    EXPECT_TRUE(resolveFont(level("textWeight", kWeightBold), QJsonObject(), remote).bold);
    EXPECT_EQ(resolveFont(QJsonObject(), screenWith(level("textSize", 12.0)), remote).size, 12)
        << "прямой ключ экрана главнее одного шрифта";
    EXPECT_EQ(resolveFont(QJsonObject(), QJsonObject(), remoteWith(level("textSize", 11.0))).size, 11)
        << "прямой ключ tiles главнее одного шрифта";
}

TEST(RemoteSchema, LegacyRoleGroupsCollapseToOneFont) {
    // Старые профили хранят роли `header`, `clock`, `footer`, `tiles`. Пока в файле нет
    // одного шрифта, они читаются как один: размер тела (наименьший явный, у 900 — 13 px),
    // вес — из `tiles`, иначе жирный. Заголовок больше не получает отдельный размер.
    const auto remote = QJsonObject{{"fonts", QJsonObject{
        {"header", QJsonObject{{"size", 19.0}, {"weight", "bold"}}},
        {"clock", QJsonObject{{"size", 13.0}, {"weight", "bold"}}},
        {"footer", QJsonObject{{"size", 13.0}, {"weight", "bold"}}},
        {"tiles", QJsonObject{{"weight", "bold"}}}}}};

    for (const auto& cell : {cellOf("ScreenLabel", "Title"), cellOf("ScreenLabel", "Clock"),
                             cellOf("ScreenSlot", "Slot1")}) {
        const auto font = resolveFont(cell, QJsonObject(), remote);
        ASSERT_TRUE(font.size.has_value());
        EXPECT_EQ(*font.size, 13);
        EXPECT_TRUE(font.bold);
    }
}

TEST(RemoteSchema, ScreenAndCellFontGroupsAreIgnored) {
    // Один шрифт на все экраны: группы экрана и ячейки больше не переопределяют его.
    const auto remote = remoteWithOneFont(16, kWeightNormal);
    const auto screen = screenWithFonts(QStringLiteral("clock"), QJsonObject{{"size", 11.0}, {"weight", "bold"}});
    const auto cell = cellOf("ScreenLabel", "Clock",
                             QJsonObject{{"font", QJsonObject{{"size", 14.0}, {"weight", "bold"}}}});

    const auto font = resolveFont(cell, screen, remote);
    ASSERT_TRUE(font.size.has_value());
    EXPECT_EQ(*font.size, 16);
    EXPECT_FALSE(font.bold);
}

TEST(RemoteSchema, WrongFontValuesAreNotValues) {
    const auto remote = QJsonObject{{"fonts", QJsonObject{{"size", QString("16")}, {"weight", "heavy"}}}};
    const auto font = resolveFont(cellOf("ScreenLabel", "Clock"), QJsonObject(), remote);
    EXPECT_FALSE(font.size.has_value()) << "строка с числом — не размер";
    EXPECT_TRUE(font.bold) << "неизвестный вес — не значение, остаётся встроенный жирный";
}

TEST(RemoteSchema, NoFontMeansFitByRect) {
    const auto font = resolveFont(cellOf("ScreenLabel", "Clock"), QJsonObject(), QJsonObject());
    EXPECT_FALSE(font.size.has_value()) << "встроенного размера нет: подбор по rect (правило 9)";
    EXPECT_TRUE(font.bold);
}

namespace {

/// Заготовка профиля в схеме v1.
QJsonObject v1Remote() {
    QJsonObject remote;
    remote["schemaVersion"] = 1;
    remote["id"] = "test";
    return remote;
}

/// Прямой прямоугольник [x, y, w, h] как ожидаемое значение теста.
QJsonArray expectedRect(qreal x, qreal y, qreal w, qreal h) {
    return QJsonArray{QJsonValue(x), QJsonValue(y), QJsonValue(w), QJsonValue(h)};
}

} // namespace

TEST(RemoteSchema, MigrationSetsSchemaVersionTwoAndIsIdempotent) {
    auto remote = v1Remote();
    EXPECT_TRUE(migrateV1toV2(remote));
    EXPECT_EQ(remote.value("schemaVersion").toInt(), 2);

    auto again = remote;
    EXPECT_FALSE(migrateV1toV2(again)) << "для v2 функция ничего не меняет";
    EXPECT_EQ(again, remote);

    // Первая миграция v1 два раза подряд даёт один результат.
    auto second = v1Remote();
    second["capabilities"] = QJsonObject{{"touch", true}};
    EXPECT_TRUE(migrateV1toV2(second));
    auto first = second;
    EXPECT_FALSE(migrateV1toV2(second));
    EXPECT_EQ(second, first);
}

// Решение владельца (02.12): `screen` и `navigation` из схемы убираются. Их не читает ни
// рендер, ни проверка, ни запись на пульт; подтвердить значение нечем — ни данными файла,
// ни семейством. В capabilities остаётся только `touch`: он решает, нажимаются ли плитки
// щелчком (`remoteView.cpp`), и он задокументирован в `SCHEMA.md`.
TEST(RemoteSchema, CapabilitiesKeepOnlyTouch) {
    auto remote = v1Remote();
    remote["capabilities"] = QJsonObject{{"touch", true}};
    remote["screens"] = QJsonArray{QJsonObject{{"id", "devices"}}};
    EXPECT_TRUE(migrateV1toV2(remote));
    EXPECT_EQ(remote.value("capabilities").toObject().keys(), QStringList{QStringLiteral("touch")});

    // Файл v1 без данных: выводить нечего, но файл становится v2 — переход и есть миграция.
    auto plain = v1Remote();
    EXPECT_TRUE(migrateV1toV2(plain));
    EXPECT_TRUE(plain.value("capabilities").toObject().isEmpty());
    EXPECT_EQ(plain.value("schemaVersion").toInt(), 2);
}

TEST(RemoteSchema, BackgroundBandsBecomeRegionsAndHeaderIsPinned) {
    auto remote = v1Remote();
    QJsonObject background;
    background["color"] = QString("#0b3442");
    background["header"] = QJsonObject{{"height", 52.0}, {"color", "#000000"}};
    background["footer"] = QJsonObject{{"height", 24.0}, {"color", "#000000"}};

    QJsonObject screen;
    screen["id"] = "devices";
    screen["background"] = background;
    remote["screens"] = QJsonArray{screen};

    (void)migrateV1toV2(remote);
    const auto migrated = remote.value("screens").toArray()[0].toObject();
    const auto regions = migrated.value("regions").toObject();

    EXPECT_EQ(regions.value("header").toObject().value("height").toDouble(), 52.0);
    EXPECT_EQ(regions.value("header").toObject().value("color").toString(), QString("#000000"));
    EXPECT_TRUE(regions.value("header").toObject().value("pinned").toBool())
        << "шапка закреплена — это решение v2";
    EXPECT_EQ(regions.value("footer").toObject().value("height").toDouble(), 24.0);
    EXPECT_FALSE(regions.value("footer").toObject().contains("pinned")) << "подвал не закрепляется";

    EXPECT_FALSE(migrated.value("background").toObject().contains("header"))
        << "zoneEditor:C5: полосы убираются из background";
    EXPECT_FALSE(migrated.value("background").toObject().contains("footer"));
    EXPECT_EQ(migrated.value("background").toObject().value("color").toString(), QString("#0b3442"))
        << "остальное в background не меняется";
}

TEST(RemoteSchema, GridAreaAndTilesAreaBecomeTheBodyRegion) {
    auto remote = v1Remote();
    remote["tiles"] = QJsonObject{{"area", QJsonArray{4.0, 40.0, 224.0, 220.0}}};

    QJsonObject screen;
    screen["id"] = "devices";
    screen["grid"] = QJsonObject{{"cols", 3.0}, {"rows", 2.0}, {"area", QJsonArray{0.0, 60.0, 200.0, 180.0}}};
    remote["screens"] = QJsonArray{screen};

    (void)migrateV1toV2(remote);
    const auto migrated = remote.value("screens").toArray()[0].toObject();

    EXPECT_EQ(migrated.value("regions").toObject().value("body").toObject().value("rect").toArray(),
              expectedRect(0, 60, 200, 180))
        << "зона плиток экрана — это body.region";
    EXPECT_FALSE(migrated.value("grid").toObject().contains("area")) << "grid.area удалён";
    EXPECT_EQ(migrated.value("grid").toObject().value("cols").toDouble(), 3.0) << "сетка осталась";

    EXPECT_EQ(remote.value("display").toObject().value("regions").toObject().value("body").toObject()
                 .value("rect").toArray(),
              expectedRect(4, 40, 224, 220))
        << "tiles.area становится display.regions.body.rect";
    EXPECT_FALSE(remote.value("tiles").toObject().contains("area"));
}

TEST(RemoteSchema, V1TextKeysBecomeTextColour) {
    auto remote = v1Remote();
    QJsonObject cell;
    cell["id"] = "Clock";
    cell["text"] = QString("#111111");

    QJsonObject screen;
    screen["id"] = "devices";
    screen["cell"] = QJsonObject{{"text", QString("#222222")}};
    screen["panel"] = QJsonObject{{"text", QString("#333333")}};
    screen["cells"] = QJsonArray{cell};
    remote["screens"] = QJsonArray{screen};

    (void)migrateV1toV2(remote);
    const auto migrated = remote.value("screens").toArray()[0].toObject();

    EXPECT_EQ(migrated.value("cell").toObject().value("textColor").toString(), QString("#222222"));
    EXPECT_FALSE(migrated.value("cell").toObject().contains("text"));
    EXPECT_EQ(migrated.value("cells").toArray()[0].toObject().value("textColor").toString(), QString("#111111"));
    EXPECT_FALSE(migrated.value("cells").toArray()[0].toObject().contains("text"));
    EXPECT_EQ(migrated.value("panel").toObject().value("textColor").toString(), QString("#333333"));
    EXPECT_FALSE(migrated.value("panel").toObject().contains("text"));
}

TEST(RemoteSchema, ZoneAliasBecomesCanonicalAndLinkedCellsFollow) {
    auto remote = v1Remote();
    remote["hardware"] = QJsonObject{{"zones", QJsonArray{QJsonObject{{"id", "ScreenLeft1"}, {"kind", "Key"}}}}};

    QJsonObject cell;
    cell["id"] = "Side";
    cell["button"] = QString("ScreenLeft1");
    QJsonObject screen;
    screen["id"] = "devices";
    screen["cells"] = QJsonArray{cell};
    remote["screens"] = QJsonArray{screen};

    (void)migrateV1toV2(remote);
    EXPECT_EQ(remote.value("hardware").toObject().value("zones").toArray()[0].toObject().value("id").toString(),
              QString("SoftLeft1"));
    EXPECT_EQ(remote.value("screens").toArray()[0].toObject().value("cells").toArray()[0].toObject()
                 .value("button").toString(), QString("SoftLeft1"))
        << "связь ячейки с кнопкой переименоывается вместе с id";
}

TEST(RemoteSchema, ScreenPanelSideAndTemporaryNamesAreNotTouched) {
    auto remote = v1Remote();
    remote["hardware"] = QJsonObject{{"zones", QJsonArray{QJsonObject{{"id", "Lef3"}, {"kind", "Key"}}}}};

    QJsonObject side;
    side["id"] = "Side";
    side["kind"] = "ScreenPanel";
    side["role"] = QString("side");
    QJsonObject screen;
    screen["id"] = "devices";
    screen["cells"] = QJsonArray{side};
    remote["screens"] = QJsonArray{screen};

    (void)migrateV1toV2(remote);
    EXPECT_EQ(remote.value("hardware").toObject().value("zones").toArray()[0].toObject().value("id").toString(),
              QString("Lef3")) << "временное имя не выдумывается заново (правило 6)";
    EXPECT_EQ(remote.value("screens").toArray()[0].toObject().value("cells").toArray()[0].toObject(), side);
}

TEST(RemoteSchema, IdenticalRegionsAreHoistedToTheDisplayDefaults) {
    const auto header = QJsonObject{{"height", 52.0}, {"color", "#000000"}, {"pinned", true}};
    QJsonObject first;
    first["id"] = "devices";
    first["regions"] = QJsonObject{{"header", header}};
    QJsonObject second;
    second["id"] = "command";
    second["regions"] = QJsonObject{{"header", header}};

    auto remote = v1Remote();
    remote["screens"] = QJsonArray{first, second};
    (void)migrateV1toV2(remote);

    const auto display = remote.value("display").toObject().value("regions").toObject();
    EXPECT_EQ(display.value("header").toObject(), header) << "общее — наверху";
    for (const auto& value : remote.value("screens").toArray()) {
        const auto regions = value.toObject().value("regions").toObject();
        EXPECT_TRUE(regions.isEmpty()) << "у экранов остаётся только переопределение";
    }

    // Разные регионы не поднимаются.
    auto mixed = v1Remote();
    mixed["screens"] = QJsonArray{QJsonObject{{"id", "devices"}, {"regions", QJsonObject{{"header", header}}}},
                                  QJsonObject{{"id", "command"},
                                             {"regions", QJsonObject{{"header", QJsonObject{{"height", 40.0}}}}}}};
    (void)migrateV1toV2(mixed);
    EXPECT_TRUE(mixed.value("display").toObject().value("regions").toObject().isEmpty());
    EXPECT_EQ(mixed.value("screens").toArray()[0].toObject().value("regions").toObject().value("header").toObject(),
              header);
}

TEST(RemoteSchema, FullV2FixtureIsNotChanged) {
    // Полное описание v2: ничего из правил v1 в нём нет, поэтому миграция не делает ничего.
    QJsonObject remote;
    remote["schemaVersion"] = 2;
    remote["id"] = "test";
    remote["capabilities"] = QJsonObject{{"screen", "lcd"}, {"navigation", "pages"}, {"touch", true}};
    remote["display"] = QJsonObject{{"rect", QJsonArray{0.0, 0.0, 232.0, 290.0}},
                                    {"regions", QJsonObject{{"header", QJsonObject{{"height", 52.0}}}}}};
    remote["fonts"] = QJsonObject{{"header", QJsonObject{{"size", 19.0}, {"weight", "bold"}}}};
    remote["tiles"] = QJsonObject{{"color", QString("#0b3442")}};
    QJsonObject cell;
    cell["id"] = "Slot1";
    cell["kind"] = QString("ScreenSlot");
    cell["region"] = QString("body");
    cell["textColor"] = QString("#ffffff");
    cell["imageFit"] = QString("contain");
    cell["textAlign"] = QString("left");
    cell["textSize"] = 15.0;
    cell["textWeight"] = QString("normal");
    cell["shadow"] = true;
    QJsonObject screen;
    screen["id"] = "devices";
    screen["regions"] = QJsonObject{{"footer", QJsonValue()}, {"body", QJsonObject{{"rect", QJsonArray{0.0, 52.0, 232.0, 238.0}}}}};
    screen["cells"] = QJsonArray{cell};
    remote["screens"] = QJsonArray{screen};

    const auto before = remote;
    EXPECT_FALSE(migrateV1toV2(remote)) << "полное v2-описание не меняется";
    EXPECT_EQ(remote, before);
}

namespace {

/// Экран с `ref` и своими регионами.
QJsonObject screenOf(qreal w, qreal h, const QJsonObject& regions) {
    QJsonObject screen;
    screen["ref"] = QJsonArray{w, h};
    if (!regions.isEmpty()) screen["regions"] = regions;
    return screen;
}

/// Пульт с дефолтами `display.regions` и физическими зонами.
QJsonObject remoteOf(const QJsonObject& displayRegions, const QJsonArray& zones) {
    QJsonObject remote;
    if (!displayRegions.isEmpty()) remote["display"] = QJsonObject{{"regions", displayRegions}};
    if (!zones.isEmpty()) remote["hardware"] = QJsonObject{{"zones", zones}};
    return remote;
}

QJsonObject zoneOf(const QString& id, const QString& kind) {
    return QJsonObject{{"id", id}, {"kind", kind}};
}

} // namespace

TEST(RemoteSchema, ScreenRegionsComeFromTheRemoteDefaults) {
    // 900-тип: дефолты пульта, у экрана своих регионов нет.
    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 52.0}, {"color", "#000000"}, {"pinned", true}}},
                                      {"footer", QJsonObject{{"height", 24.0}, {"color", "#000000"}}}};
    const auto regions = screenRegions(screenOf(232, 290, QJsonObject()), remoteOf(defaults, QJsonArray{}));

    EXPECT_EQ(regions.header, QRectF(0, 0, 232, 52));
    EXPECT_EQ(regions.footer, QRectF(0, 266, 232, 24));
    EXPECT_EQ(regions.body, QRectF(0, 52, 232, 214));
    EXPECT_EQ(regions.tiles, regions.body) << "без явной зоны плиток плитки — это body";
    EXPECT_EQ(regions.headerColor, QColor("#000000"));
    EXPECT_TRUE(regions.headerPinned);
}

TEST(RemoteSchema, ScreenRegionOverridesOnlyItsOwnKeys) {
    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 52.0}, {"color", "#000000"}, {"pinned", true}}}};
    const auto regions = screenRegions(screenOf(232, 290, QJsonObject{{"header", QJsonObject{{"height", 40.0}}}}),
                                       remoteOf(defaults, QJsonArray{}));

    EXPECT_EQ(regions.header, QRectF(0, 0, 232, 40)) << "высота экрана главнее дефолта";
    EXPECT_EQ(regions.headerColor, QColor("#000000")) << "цвет остался с уровня пульта";
    EXPECT_TRUE(regions.headerPinned) << "pinned тоже решается по каскаду";
}

TEST(RemoteSchema, HeaderAndFooterPicturesComeFromTheRegion) {
    // Решение владельца 29.11: шапка и подвал, как фон и плитка, задаются цветом или
    // готовым спрайтом. Картинка региона решается по тому же каскаду, что и цвет.
    const auto screen = screenOf(100, 100, QJsonObject{
        {"header", QJsonObject{{"height", 20.0}, {"image", "sprites/head_900.png"}}},
        {"footer", QJsonObject{{"height", 10.0}, {"image", "sprites/foot_900.png"}}}});
    const auto regions = screenRegions(screen, QJsonObject());

    EXPECT_EQ(regions.headerImage, "sprites/head_900.png");
    EXPECT_EQ(regions.footerImage, "sprites/foot_900.png");

    // Картинка на уровне пульта тоже работает; пустая строка — не значение.
    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 20.0}, {"image", "sprites/head_600.png"}}}};
    EXPECT_EQ(screenRegions(screenOf(100, 100, QJsonObject{}), remoteOf(defaults, QJsonArray{})).headerImage,
              "sprites/head_600.png");
    EXPECT_TRUE(screenRegions(screenOf(100, 100, QJsonObject{{"header", QJsonObject{{"height", 20.0},
                                                                                  {"image", QString()}}}}),
                              QJsonObject()).headerImage.isEmpty());
}

TEST(RemoteSchema, NullRegionRemovesTheDefaultRegion) {
    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 52.0}}},
                                      {"footer", QJsonObject{{"height", 24.0}, {"color", "#000000"}}}};
    const auto regions = screenRegions(screenOf(232, 290, QJsonObject{{"footer", QJsonValue()}}),
                                       remoteOf(defaults, QJsonArray{}));

    EXPECT_TRUE(regions.footer.isEmpty()) << "`footer: null` — подвала нет";
    EXPECT_FALSE(regions.footerColor.isValid());
    EXPECT_EQ(regions.header, QRectF(0, 0, 232, 52));
    EXPECT_EQ(regions.body, QRectF(0, 52, 232, 238)) << "остаток — без подвала";
}

TEST(RemoteSchema, SideRegionsFitBetweenHeaderAndFooter) {
    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 52.0}}},
                                      {"footer", QJsonObject{{"height", 24.0}}},
                                      {"left", QJsonObject{{"width", 40.0}, {"color", "#111111"}}},
                                      {"right", QJsonObject{{"width", 30.0}}}};
    const auto regions = screenRegions(screenOf(232, 290, QJsonObject()), remoteOf(defaults, QJsonArray{}));

    EXPECT_EQ(regions.left, QRectF(0, 52, 40, 214)) << "боковые регионы — между шапкой и подвалом";
    EXPECT_EQ(regions.right, QRectF(202, 52, 30, 214));
    EXPECT_EQ(regions.body, QRectF(40, 52, 162, 214)) << "body — остаток между боковыми";
    EXPECT_EQ(regions.leftColor, QColor("#111111"));
    EXPECT_FALSE(regions.rightColor.isValid()) << "без color регион прозрачен";
}

TEST(RemoteSchema, ExplicitBodyRectIsTheTileZone) {
    const auto regions = screenRegions(
        screenOf(232, 290, QJsonObject{{"body", QJsonObject{{"rect", QJsonArray{20.0, 60.0, 180.0, 200.0}}}}}),
        remoteOf(QJsonObject{}, QJsonArray{}));

    EXPECT_EQ(regions.body, QRectF(20, 60, 180, 200));
    EXPECT_EQ(regions.tiles, regions.body);

    // Без региона и без rect — весь экран (650-тип).
    const auto plain = screenRegions(screenOf(172, 182, QJsonObject()), remoteOf(QJsonObject{}, QJsonArray{}));
    EXPECT_TRUE(plain.header.isEmpty());
    EXPECT_TRUE(plain.footer.isEmpty());
    EXPECT_EQ(plain.body, QRectF(0, 0, 172, 182));
    EXPECT_EQ(plain.tiles, QRectF(0, 0, 172, 182));
}

TEST(RemoteSchema, BandsThatDoNotFitGiveNoRegions) {
    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 200.0}}},
                                      {"footer", QJsonObject{{"height", 100.0}}}};
    const auto regions = screenRegions(screenOf(232, 290, QJsonObject()), remoteOf(defaults, QJsonArray{}));

    EXPECT_TRUE(regions.header.isEmpty());
    EXPECT_TRUE(regions.footer.isEmpty());
    EXPECT_TRUE(regions.body.isEmpty());
    EXPECT_TRUE(regions.left.isEmpty());
    EXPECT_TRUE(regions.tiles.isEmpty());

    // Некорректный ref — тоже ничего.
    const auto broken = screenRegions(QJsonObject{{"ref", QJsonArray{0, 0}}}, remoteOf(defaults, QJsonArray{}));
    EXPECT_TRUE(broken.body.isEmpty());
}

TEST(RemoteSchema, SideButtonsAreCountedFromThePhysicalZones) {
    const QJsonArray zones = QJsonArray{zoneOf("SoftLeft1", "ScreenSoft"), zoneOf("SoftLeft2", "ScreenSoft"),
                                        zoneOf("SoftLeft3", "ScreenSoft"), zoneOf("SoftLeft4", "ScreenSoft"),
                                        zoneOf("SoftRight1", "ScreenSoft"), zoneOf("Play", "Key")};
    const auto regions = screenRegions(screenOf(320, 240, QJsonObject{}), remoteOf(QJsonObject{}, zones));
    EXPECT_EQ(regions.leftButtons, 4);
    EXPECT_EQ(regions.rightButtons, 1);

    // Алиас v1 считается по канону словаря.
    const auto alias = screenRegions(screenOf(320, 240, QJsonObject{}),
                                    remoteOf(QJsonObject{}, QJsonArray{zoneOf("ScreenLeft1", "ScreenSoft")}));
    EXPECT_EQ(alias.leftButtons, 1) << "ScreenLeft1 — алиас SoftLeft1";

    // 1000-тип: зон мягких клавиш нет.
    const auto none = screenRegions(screenOf(320, 240, QJsonObject{}),
                                    remoteOf(QJsonObject{}, QJsonArray{zoneOf("UpArrow", "PagePrev")}));
    EXPECT_EQ(none.leftButtons, 0);
    EXPECT_EQ(none.rightButtons, 0);
}

TEST(RemoteSchema, V1BandsAreStillReadByTheRegionModel) {
    // Схема v1: полосы в background, регионов нет.
    QJsonObject screen;
    screen["ref"] = QJsonArray{100, 200};
    screen["background"] = QJsonObject{{"header", QJsonObject{{"height", 30}, {"color", "#112233"}}},
                                       {"footer", QJsonObject{{"height", 20}}}};

    const auto regions = screenRegions(screen, remoteOf(QJsonObject{}, QJsonArray{}));
    EXPECT_EQ(regions.header, QRectF(0, 0, 100, 30));
    EXPECT_EQ(regions.footer, QRectF(0, 180, 100, 20));
    EXPECT_EQ(regions.body, QRectF(0, 30, 100, 150));
    EXPECT_EQ(regions.headerColor, QColor("#112233"));

    // v2 главнее v1: экран убирает подвал, который был в background.
    QJsonObject v2 = screen;
    v2["regions"] = QJsonObject{{"footer", QJsonValue()}};
    const auto hoisted = screenRegions(v2, remoteOf(QJsonObject{}, QJsonArray{}));
    EXPECT_TRUE(hoisted.footer.isEmpty());
    EXPECT_EQ(hoisted.body, QRectF(0, 30, 100, 170));
}

TEST(RemoteSchema, ScreenZonesIsAWrapperOverScreenRegions) {
    namespace resources = harmony::app::remoteResources;

    const auto defaults = QJsonObject{{"header", QJsonObject{{"height", 30.0}, {"color", "#112233"}}},
                                      {"footer", QJsonObject{{"height", 20.0}}}};
    const auto remote = remoteOf(defaults, QJsonArray{});
    const auto screen = screenOf(100, 200, QJsonObject{});

    const auto zones = resources::screenZones(screen, remote);
    const auto regions = screenRegions(screen, remote);

    EXPECT_TRUE(zones.any);
    EXPECT_EQ(zones.header, regions.header);
    EXPECT_EQ(zones.body, regions.body);
    EXPECT_EQ(zones.footer, regions.footer);
    EXPECT_EQ(zones.headerColor, regions.headerColor);
    EXPECT_EQ(zones.footerColor, regions.footerColor);

    // Регионов нет — обёртка говорит то же, что и модель.
    const auto none = resources::screenZones(screenOf(100, 200, QJsonObject{}), remoteOf(QJsonObject{}, QJsonArray{}));
    EXPECT_FALSE(none.any);

    // Без второго аргумента читается v1 (старые вызовы работают).
    QJsonObject v1;
    v1["ref"] = QJsonArray{100, 200};
    v1["background"] = QJsonObject{{"header", QJsonObject{{"height", 50}}}};
    const auto legacy = resources::screenZones(v1);
    EXPECT_TRUE(legacy.any);
    EXPECT_EQ(legacy.header, QRectF(0, 0, 100, 50));
    EXPECT_EQ(legacy.body, QRectF(0, 50, 100, 150));
}

TEST(RemoteSchema, CellStyleUsesTheOneFont) {
    const auto remote = remoteWithOneFont(16, kWeightBold);

    const auto style = resolveCellStyle(cellOf("ScreenLabel", "Title"), QJsonObject(), remote);
    EXPECT_EQ(style.textSize, 16) << "все подписи берут один шрифт пульта";
    EXPECT_TRUE(style.bold);

    // Ключ ячейки главнее одного шрифта.
    EXPECT_EQ(resolveCellStyle(cellOf("ScreenLabel", "Title", QJsonObject{{"textSize", 12.0}}), QJsonObject(),
                               remote).textSize, 12);

    // Ячейка без шрифта — дефолт: размер подбирается по rect.
    const auto plain = resolveCellStyle(cellOf("ScreenPanel", "BandTop"), QJsonObject(), QJsonObject());
    EXPECT_FALSE(plain.textSize.has_value());
    EXPECT_TRUE(plain.bold);
}

// Шаг `V6c` (`zoneEditor:E7`): редактору нужно знать, с какого уровня каскада взято значение поля.
TEST(RemoteSchema, StyleLevelNamesTheLevelTheValueComesFrom) {
    // Профиль пульта: значения `tiles`; уровень ячейки и `cell` экрана передаются отдельно.
    const QJsonObject remote = QJsonObject{{"tiles", QJsonObject{{"textLines", 1.0}}}};

    EXPECT_TRUE(styleLevel(QJsonObject(), screenWith(QJsonObject()), remote, QStringLiteral("content")).isEmpty())
        << "без значения на уровнях — встроенный дефолт";

    EXPECT_EQ(styleLevel(QJsonObject(), screenWith(QJsonObject{{"iconPosition", QStringLiteral("left")}}), remote,
                         QStringLiteral("iconPosition")), "screen");
    EXPECT_EQ(styleLevel(QJsonObject(), screenWith(QJsonObject()), remote, QStringLiteral("textLines")), "tiles");

    EXPECT_EQ(styleLevel(level("textLines", 1.0), screenWith(QJsonObject{{"textLines", 2.0}}), remote,
                         QStringLiteral("textLines")), "cell") << "значение ячейки идёт раньше экрана";

    // Пустая строка — не значение: уровень пропускается, значение берётся с следующего.
    EXPECT_EQ(styleLevel(QJsonObject{{"iconPosition", QString()}},
                         screenWith(QJsonObject{{"iconPosition", QStringLiteral("left")}}), remote,
                         QStringLiteral("iconPosition")), "screen");

    // Ячейка с ключом: источник — она, даже когда значения есть выше.
    EXPECT_EQ(styleLevel(QJsonObject{{"iconPosition", QStringLiteral("center")}},
                         screenWith(QJsonObject{{"iconPosition", QStringLiteral("left")}}), remote,
                         QStringLiteral("iconPosition")), "cell");
}

// Шаг `V6e` (решение владельца 28.11): дефолты содержимого плитки — по группе вида в таблице
// пультов. Порядок каскада: cell → `cell` экрана → `tiles` → группа вида → встроенный дефолт.
TEST(RemoteSchema, ViewGroupIsTheLevelAfterTheProfile) {
    const QJsonObject remote = QJsonObject{{"id", QStringLiteral("650")}};

    // 600-серия: на настоящем пульте значков устройств и активностей нет, поэтому группа
    // даёт `text`, и правило размера шрифта — доля меньшей стороны.
    const auto style = resolveCellStyle(QJsonObject(), QJsonObject(), remote);
    EXPECT_EQ(style.content, QStringLiteral("text"));
    EXPECT_EQ(style.textRatio.value_or(0.0), 0.25);

    // Значение профиля главнее группы: группа работает только там, где значения нет.
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(),
                               remoteWith(QJsonObject{{"content", QStringLiteral("icon-text")}})).content,
              QStringLiteral("icon-text"));

    // Модели вне групп — встроенный дефолт схемы.
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(),
                               QJsonObject{{"id", QStringLiteral("525")}}).content, kContentIconText);
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).content, kContentIconText);
}

TEST(RemoteSchema, StyleLevelNamesTheViewGroup) {
    const QJsonObject remote = QJsonObject{{"id", QStringLiteral("650")}};
    EXPECT_EQ(styleLevel(QJsonObject(), QJsonObject(), remote, QStringLiteral("content")), "view group");

    // Значение профиля и значение ячейки называются своими уровнями.
    EXPECT_EQ(styleLevel(QJsonObject(), QJsonObject(), remoteWith(QJsonObject{{"content", QStringLiteral("text")}}),
                         QStringLiteral("content")), "tiles");
    EXPECT_EQ(styleLevel(level("content", QStringLiteral("icon")), QJsonObject(), remote,
                         QStringLiteral("content")), "cell");
}

TEST(RemoteSchema, FontSizeComesFromTheGroupRatioWhenDataHasNoNumber) {
    const auto group = resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject{{"id", QStringLiteral("650")}});

    // Правило одно: доля меньшей стороны плитки. Плитка 100×60, доля группы 0.25 → 15 px.
    EXPECT_EQ(group.textPixels(60), 15);

    // Число из данных главнее правила группы.
    EXPECT_EQ(resolveCellStyle(level("textSize", 14.0), QJsonObject(),
                               QJsonObject{{"id", QStringLiteral("650")}}).textPixels(60), 14);

    // Модели вне групп — встроенная доля 0.22 (решение программы, не измерение): 13 px.
    EXPECT_EQ(resolveCellStyle(QJsonObject(), QJsonObject(), QJsonObject()).textPixels(60), 13);
}

// UI6 п. 4 (правило C5): наведение единой схемы при сохранении редактора.
TEST(RemoteSchema, MoveBackgroundBandsTurnsV1BandsIntoRegions) {
    const QJsonObject header{
        {"height", 50.0}, {"color", "#112233"}, {"image", "sprites/head.png"}};
    const QJsonObject footer{{"height", 24.0}};
    auto screen = [](const QJsonObject& band) {
        return QJsonObject{{"id", QStringLiteral("test")},
                           {"background",
                            QJsonObject{{"header", band}, {"footer", QJsonObject{{"height", 24.0}}}}}};
    };
    QJsonObject remote{{"screens", QJsonArray{screen(header), screen(header)}}};

    EXPECT_TRUE(moveBackgroundBands(remote)) << "полосы v1 есть — наведение обязано что-то сделать";
    const auto screens = remote.value("screens").toArray();
    for (int i = 0; i < screens.size(); ++i) {
        const auto value = screens[i].toObject();
        const auto regions = value.value("regions").toObject();
        const auto background = value.value("background").toObject();
        // Объект полосы перенесён как есть, у шапки добавлен `pinned` (правило C5).
        EXPECT_EQ(regions.value("header").toObject().value("height").toDouble(), 50.0);
        EXPECT_EQ(regions.value("header").toObject().value("color").toString(), "#112233");
        EXPECT_EQ(regions.value("header").toObject().value("image").toString(), "sprites/head.png");
        EXPECT_TRUE(regions.value("header").toObject().value("pinned").toBool());
        EXPECT_EQ(regions.value("footer").toObject().value("height").toDouble(), 24.0);
        EXPECT_FALSE(background.contains("header"));
        EXPECT_FALSE(background.contains("footer"));
    }
    // Повторное наведение ничего не находит.
    EXPECT_FALSE(moveBackgroundBands(remote));
}

// UI6 п. 4 (правило C5): одинаковые регионы всех экранов поднимаются в `display.regions`.
TEST(RemoteSchema, HoistCommonRegionsMovesIdenticalBandsToTheRemote) {
    const QJsonObject header{{"height", 50.0}, {"color", "#000000"}};
    const QJsonObject footer{{"height", 24.0}};
    auto screen = [](const QJsonObject& headerRegion, const QJsonObject& footerRegion) {
        return QJsonObject{{"id", QStringLiteral("test")},
                           {"regions", QJsonObject{{"header", headerRegion}, {"footer", footerRegion}}}};
    };

    // Один экран не поднимает: «общим» регион может быть только у нескольких экранов.
    QJsonObject single{{"screens", QJsonArray{screen(header, footer)}}};
    EXPECT_FALSE(hoistCommonRegions(single));
    EXPECT_TRUE(single.value("display").toObject().value("regions").toObject().isEmpty());

    // Разные шапки не поднимаются, одинаковый подвал — поднимается.
    QJsonObject different{{"screens",
                           QJsonArray{screen(header, footer),
                                      screen(QJsonObject{{"height", 60.0}, {"color", "#000000"}}, footer)}}};
    EXPECT_TRUE(hoistCommonRegions(different));
    const auto lifted = different.value("display").toObject().value("regions").toObject();
    EXPECT_FALSE(lifted.contains("header")) << "разные шапки не могут стать общим регионом";
    EXPECT_EQ(lifted.value("footer").toObject().value("height").toDouble(), 24.0);
    for (const auto& value : different.value("screens").toArray())
        EXPECT_FALSE(value.toObject().value("regions").toObject().contains("footer"));

    // Одинаковые шапка и подвал у всех экранов поднимаются оба.
    QJsonObject same{{"screens", QJsonArray{screen(header, footer), screen(header, footer)}}};
    EXPECT_TRUE(hoistCommonRegions(same));
    const auto both = same.value("display").toObject().value("regions").toObject();
    EXPECT_EQ(both.value("header").toObject(), header);
    EXPECT_EQ(both.value("footer").toObject(), footer);
}

