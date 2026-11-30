/**
 * @file remoteSchema.cpp
 * @brief Каскад стиля ячейки экрана (`zoneEditor:C3`): значения берутся по уровням
 *        cell → `cell` экрана → `tiles` пульта → группа вида → встроенный дефолт.
 *
 * Группа вида — строка таблицы каталога (решение владельца 28.11): дефолты оформления плитки
 * одинаковы у моделей одной группы, поэтому значения лежат в таблице, а не в списке моделей
 * и не в условии по id модели.
 *
 * Шрифт подписи решается той же очередью уровней, но источником может быть именованная
 * группа `fonts` (решение владельца 25.11: `header`, `clock`, `footer`, `tiles`). Прямой
 * ключ уровня (`textSize`, `textWeight`) главнее группы этого же уровня.
 *
 * Уровень, где значения нет, пропускается: пустая строка, `null`, некорректный цвет,
 * число как строка и слово не из списка разрешённых значений — не значение. Встроенный
 * дефолт — значения, которые раньше были зашиты в `remoteViewPaint.cpp` (шаг U8).
 */

#include "remoteSchema.h"

#include "harmony/core/keyVocabulary.h"
#include "harmony/core/remoteCatalog.h"

#include <QFontMetricsF>

#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <utility>

namespace harmony::app::remoteSchema {

namespace {

using Levels = std::array<const QJsonObject*, 4>;

/// Значение ключа на уровне. Пустая строка и null — не значение.
std::optional<QString> word(const QJsonObject& level, const QString& key) {
    const auto value = level.value(key);
    if (!value.isString()) return std::nullopt;
    const QString text = value.toString();
    if (text.isEmpty()) return std::nullopt;
    return text;
}

/// Слово только из списка разрешённых значений; другое слово — не значение.
std::optional<QString> wordFrom(const QJsonObject& level, const QString& key,
                                const std::initializer_list<QString>& allowed) {
    const auto text = word(level, key);
    if (!text || std::ranges::find(allowed, *text) == allowed.end()) return std::nullopt;
    return text;
}

/// Цвет; некорректное значение — не значение.
std::optional<QColor> colour(const QJsonObject& level, const QString& key) {
    const auto text = word(level, key);
    if (!text) return std::nullopt;
    const QColor value(*text);
    if (!value.isValid()) return std::nullopt;
    return value;
}

/// Число; строка с числом — не значение.
std::optional<qreal> number(const QJsonObject& level, const QString& key) {
    const auto value = level.value(key);
    if (!value.isDouble()) return std::nullopt;
    return value.toDouble();
}

std::optional<int> integer(const QJsonObject& level, const QString& key) {
    const auto value = number(level, key);
    if (!value) return std::nullopt;
    return static_cast<int>(std::lround(*value));
}

std::optional<bool> flag(const QJsonObject& level, const QString& key) {
    const auto value = level.value(key);
    if (!value.isBool()) return std::nullopt;
    return value.toBool();
}

std::optional<int> alignment(const QJsonObject& level, const QString& key) {
    const auto text = wordFrom(level, key, {kAlignLeft, kAlignCenter, kAlignRight});
    if (!text) return std::nullopt;
    if (*text == kAlignLeft) return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    if (*text == kAlignRight) return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
    return static_cast<int>(Qt::AlignHCenter | Qt::AlignVCenter);
}

std::optional<QString> imageFitValue(const QJsonObject& level, const QString& key) {
    return wordFrom(level, key, {kDefaultImageFit, QStringLiteral("contain"), QStringLiteral("cover")});
}

std::optional<QString> weightValue(const QJsonObject& level, const QString& key) {
    return wordFrom(level, key, {kWeightNormal, kWeightBold});
}

// ── содержимое плитки (`V6a`) ─────────────────────────────────────────────────

std::optional<QString> contentValue(const QJsonObject& level, const QString& key) {
    return wordFrom(level, key, {kContentIcon, kContentText, kContentIconText});
}

std::optional<QString> iconPositionValue(const QJsonObject& level, const QString& key) {
    return wordFrom(level, key, {kIconLeft, kIconTop});
}

/// Доля стороны; число вне 0.1…1.0 — не значение (диапазон — решение владельца 28.11).
std::optional<qreal> iconSizeValue(const QJsonObject& level, const QString& key) {
    const auto value = number(level, key);
    if (!value || *value < kIconSizeMin || *value > kIconSizeMax) return std::nullopt;
    return value;
}

/// Максимум строк подписи; значения — 1 и 2.
std::optional<int> textLinesValue(const QJsonObject& level, const QString& key) {
    const auto value = integer(level, key);
    if (!value || (*value != 1 && *value != 2)) return std::nullopt;
    return value;
}

/// `text` — имя той же подписи в схеме v1: читается, когда `textColor` нет на этом уровне.
std::optional<QColor> textColour(const QJsonObject& level, const QString& key) {
    const auto value = colour(level, key);
    if (value) return value;
    return colour(level, "text");
}

/// Первое значение по уровням каскада; нигде нет — встроенный дефолт.
template <typename T>
T firstOf(const Levels& levels, const QString& key,
          std::optional<T> (*read)(const QJsonObject&, const QString&), const T& fallback) {
    for (const auto* level : levels) {
        const auto value = read(*level, key);
        if (value) return *value;
    }
    return fallback;
}

// ── группа вида (`V6e`) ──────────────────────────────────────────────────────

/// Строка таблицы групп для модели профиля: `id` profile.json — id модели.
const harmony::ViewGroup* groupOf(const QJsonObject& remote) {
    const QString id = remote.value("id").toString();
    return id.isEmpty() ? nullptr : harmony::viewGroup(id.toStdString());
}

/// Значения группы вида как уровень каскада: пустая строка и 0 — значения нет.
QJsonObject groupLevel(const harmony::ViewGroup* group) {
    QJsonObject level;
    if (group == nullptr) return level;
    const auto put = [&](const char* key, std::string_view value) {
        if (!value.empty()) level[QString::fromLatin1(key)] = QString::fromStdString(std::string(value));
    };
    put("content", group->content);
    put("iconPosition", group->iconPosition);
    put("textAlign", group->textAlign);
    if (group->iconSize > 0.0) level["iconSize"] = group->iconSize;
    if (group->textLines > 0) level["textLines"] = group->textLines;
    return level;
}

// ── шрифт ────────────────────────────────────────────────────────────────────

/// Один шрифт пульта (`V6g`, решение владельца 29.11): `fonts` — объект `{size, weight}`.
///
/// Старые профили хранят роли `header`, `clock`, `footer`, `tiles`. Пока одного шрифта в
/// файле нет, роли сводятся к одному значению: размер — наименьший явный (размер тела,
/// у 900 — 13 px), вес — из `tiles`, иначе встроенный жирный. Заголовок больше не получает
/// отдельный размер: одно правило для всего текста.
QJsonObject oneFont(const QJsonObject& remote) {
    const QJsonObject fonts = remote.value("fonts").toObject();
    if (fonts.isEmpty()) return {};
    // Новый вид: сам объект и есть шрифт.
    if (fonts.contains("size") || fonts.contains("weight")) return fonts;

    QJsonObject font;
    std::optional<int> size;
    for (const auto& value : fonts) {
        if (!value.isObject()) continue;
        const auto roleSize = integer(value.toObject(), "size");
        if (roleSize && (!size || *roleSize < *size)) size = *roleSize;
    }
    if (size) font.insert("size", *size);
    const auto tiles = fonts.value(QStringLiteral("tiles")).toObject();
    if (const auto weight = wordFrom(tiles, "weight", {kWeightNormal, kWeightBold})) font.insert("weight", *weight);
    return font;
}

} // namespace

Font resolveFont(const QJsonObject& cell, const QJsonObject& screen, const QJsonObject& remote) {
    const QJsonObject screenCell = screen.value("cell").toObject();
    const QJsonObject tiles = remote.value("tiles").toObject();
    const std::array<const QJsonObject*, 3> levels = {&cell, &screenCell, &tiles};

    Font font;
    // Прямые ключи по каскаду: ячейка → `cell` экрана → `tiles` пульта. Они главнее одного
    // шрифта пульта (например, у отдельной подписи может быть свой размер).
    for (const auto* level : levels) {
        if (const auto size = integer(*level, "textSize")) {
            font.size = *size;
            break;
        }
    }
    std::optional<bool> directBold;
    for (const auto* level : levels) {
        if (const auto weight = weightValue(*level, "textWeight")) {
            directBold = *weight == kWeightBold;
            break;
        }
    }

    // Один шрифт пульта применяется ко всему тексту: заголовку, служебным надписям,
    // подписям у экрана и плиткам.
    const QJsonObject fonts = oneFont(remote);
    if (!font.size) font.size = integer(fonts, "size");
    if (directBold) font.bold = *directBold;
    else if (const auto weight = wordFrom(fonts, "weight", {kWeightNormal, kWeightBold}))
        font.bold = *weight == kWeightBold;
    return font;
}

CellStyle resolveCellStyle(const QJsonObject& cell, const QJsonObject& screen,
                           const QJsonObject& remote, std::optional<bool> hasIconData) {
    const QJsonObject screenCell = screen.value("cell").toObject();
    const QJsonObject tiles = remote.value("tiles").toObject();
    const QJsonObject group = groupLevel(groupOf(remote));
    const Levels levels = {&cell, &screenCell, &tiles, &group};

    CellStyle style;
    style.color = firstOf(levels, "color", colour, kDefaultTileColour);
    style.border = firstOf(levels, "border", colour, kDefaultBorderColour);
    style.textColor = firstOf(levels, "textColor", textColour, kDefaultTextColour);
    style.image = firstOf(levels, "image", word, QString());
    style.imageFit = firstOf(levels, "imageFit", imageFitValue, kDefaultImageFit);
    style.radius = firstOf(levels, "radius", number, kDefaultRadius);
    style.shadow = firstOf(levels, "shadow", flag, false);
    // Содержимое плитки (`V6a`): значение по каскаду, иначе встроенный дефолт.
    style.content = firstOf(levels, "content", contentValue, kContentIconText);
    style.iconPosition = firstOf(levels, "iconPosition", iconPositionValue, kIconTop);
    // `iconSize` — опциональное значение: встроенного числа нет, дефолт решается по положению
    // значка (`iconSizeFor()`), поэтому здесь находится только значение из данных.
    for (const auto* level : levels) {
        const auto value = iconSizeValue(*level, "iconSize");
        if (value) {
            style.iconSize = *value;
            break;
        }
    }
    style.textLines = firstOf(levels, "textLines", textLinesValue, kDefaultTextLines);
    // Дефолт выравнивания (`V6f`, решение владельца 29.11): текст плитки без значка — по
    // центру; положение значка `left` выравнивает текст влево, только когда значок
    // показывается. Если значок неизвестен (редактор), решаем по `content`: `text` значит
    // текста без значка, `icon-text` и `icon` — значок есть.
    const bool noIcon = hasIconData.has_value() ? !*hasIconData : style.content == kContentText;
    const int defaultAlign = !noIcon && style.iconPosition == kIconLeft
        ? static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter)
        : static_cast<int>(Qt::AlignHCenter | Qt::AlignVCenter);
    style.textAlign = firstOf(levels, "textAlign", alignment, defaultAlign);

    // Доля размера шрифта (`V6e`): её даёт только таблица групп вида, поэтому значения нет
    // для модели вне групп, и работает встроенная доля.
    if (const auto* row = groupOf(remote); row != nullptr && row->textRatio > 0.0)
        style.textRatio = row->textRatio;

    // Шрифт подписи: прямые ключи по уровням, затем именованная группа, затем дефолт.
    // Встроенного размера нет: отсутствие числа — решение «подобрать по rect» (правило 9).
    const Font font = resolveFont(cell, screen, remote);
    style.textSize = font.size;
    style.bold = font.bold;
    return style;
}

QString styleLevel(const QJsonObject& cell, const QJsonObject& screen, const QJsonObject& remote,
                   const QString& key) {
    const QJsonObject screenCell = screen.value("cell").toObject();
    const QJsonObject tiles = remote.value("tiles").toObject();
    // Размер текста (`V6f`): число уровня, иначе группа шрифта, иначе для плитки доля
    // группы вида. Пусто — правило подбора по rect (у подписи) или встроенная доля.
    if (key == QLatin1String("textSize")) {
        const std::array<std::pair<QString, QJsonObject>, 3> numberLevels = {
            std::pair{QStringLiteral("cell"), cell},
            std::pair{QStringLiteral("screen"), screenCell},
            std::pair{QStringLiteral("tiles"), tiles}};
        for (const auto& [level, values] : numberLevels)
            if (values.value(key).isDouble()) return level;
        if (resolveFont(cell, screen, remote).size) return QStringLiteral("fonts");
        // Плитка — те же виды, что у `isTileCell()` редактора: Slot, Key и Side.
        const QString kind = cell.value("kind").toString(QStringLiteral("ScreenSlot"));
        const bool tile = kind == QLatin1String("ScreenSlot") || kind == QLatin1String("ScreenKey")
            || kind == QLatin1String("ScreenSide");
        if (const auto* row = groupOf(remote); tile && row != nullptr && row->textRatio > 0.0)
            return QStringLiteral("view group");
        return {};
    }
    const std::array<std::pair<QString, QJsonObject>, 4> levels = {
        std::pair{QStringLiteral("cell"), cell},
        std::pair{QStringLiteral("screen"), screenCell},
        std::pair{QStringLiteral("tiles"), tiles},
        std::pair{QStringLiteral("view group"), groupLevel(groupOf(remote))}};
    for (const auto& [level, values] : levels) {
        const auto value = values.value(key);
        // Ключа нет — уровень пропускается (`value()` возвращает Undefined для отсутствующего ключа).
        if (value.isUndefined() || value.isNull()) continue;
        if (value.isString() && value.toString().isEmpty()) continue;
        return level;
    }
    return {};
}

// ── раскладка содержимого плитки (`V6a`) ──────────────────────────────────────
namespace {

/// Высоты считаются из вещественных величин: 28 может получиться как
/// 27.999999999999996, и деление на высоту строки дало бы одну строку вместо двух.
constexpr qreal kEpsilon = 1e-9;

/// Поле плитки: отступ по меньшей стороне (тот же отступ, что у рендера сегодня).
QRectF tileContent(const QRectF& rect) {
    const qreal pad = std::min(rect.width(), rect.height()) * 0.08;
    return rect.adjusted(pad, pad, -pad, -pad);
}

/// Строки подписи: перенос по словам, максимум `maxLines`. Не влезло — многоточие в
/// последней строке; слово длиннее строки тоже сокращается.
QStringList tileLines(const QFontMetricsF& metrics, const QString& text, qreal width, int maxLines) {
    QStringList lines;
    if (text.isEmpty() || width <= 0 || maxLines <= 0) return lines;

    const QStringList words = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty()) return lines;

    const auto join = [&](int from, int to) {
        QString line;
        for (int i = from; i < to; ++i) {
            if (!line.isEmpty()) line += QLatin1Char(' ');
            line += words[i];
        }
        return line;
    };

    int first = 0;
    while (first < words.size() && static_cast<int>(lines.size()) < maxLines) {
        int last = first;
        while (last + 1 < words.size() && metrics.horizontalAdvance(join(first, last + 2)) <= width) ++last;

        QString line = join(first, last + 1);
        if (metrics.horizontalAdvance(line) > width) {
            // Слово длиннее строки: показываем то, что влезает, с многоточием.
            line = metrics.elidedText(line, Qt::ElideRight, width);
        } else if (last + 1 < words.size() && static_cast<int>(lines.size()) + 1 >= maxLines) {
            // Последняя разрешённая строка, а текст ещё не кончился: многоточие в ней.
            line = metrics.elidedText(join(first, words.size()), Qt::ElideRight, width);
        }
        lines.append(line);
        first = last + 1;
    }
    return lines;
}

} // namespace

TileLayout layoutTile(QRectF rect, const CellStyle& style, bool hasIcon, const QString& text,
                      const QFont& font, qreal aspect) {
    TileLayout layout;
    layout.textAlign = style.textAlign;
    if (rect.isEmpty()) return layout;

    // Размер шрифта — одно правило (шаг `V6e`): число из данных, иначе доля группы вида,
    // иначе встроенная доля. Строки считаются этим размером, поэтому вызывающий код рисует
    // строки с `layout.pixels`.
    layout.pixels = style.textPixels(std::min(rect.width(), rect.height()));
    QFont sized = font;
    sized.setPixelSize(layout.pixels);
    const QFontMetricsF metrics(sized);

    const QRectF content = tileContent(rect);
    if (content.isEmpty()) return layout;

    layout.lineHeight = static_cast<int>(metrics.height());
    const int maxLines = layout.lineHeight > 0 ? style.textLines : 0;

    // Значок сохраняет отношение картинки (решение владельца 28.11): доля меньшей стороны
    // плитки задаёт высоту, ширина = высота × отношение. Без значка в данных `icon` и
    // `icon-text` решаются как `text` (план V6).
    const qreal side = std::min(content.width(), content.height());
    const qreal ratio = aspect > 0.0 ? aspect : 1.0;
    const bool icon = style.showsIcon(hasIcon);
    const bool caption = !text.isEmpty() && (!icon || style.content != kContentIcon);
    const qreal size = side * style.iconSizeFor();
    const qreal gap = side * 0.04;

    // Строки подписи занимают место первыми: значок получает то, что остаётся после них
    // (так рисуются плитки 1000/1100, шаг V6). Строки ограничены высотой плитки.
    int lines = 0;
    if (caption) {
        const qreal free = content.height() - gap;
        lines = std::min(maxLines,
                         static_cast<int>(free > 0 ? std::floor((free + kEpsilon) / static_cast<qreal>(layout.lineHeight)) : 0));
    }

    if (icon) {
        const bool left = style.iconPosition == kIconLeft;
        // Место, которое значок может занять: при подписи сверху — высота после строк,
        // при значке слева — вся высота поля; ширина — поле минус зазор, если подпись есть.
        const qreal needed = static_cast<qreal>(lines) * layout.lineHeight + gap;
        const qreal maxHeight = (caption && !left) ? std::max<qreal>(0.0, content.height() - needed)
                                                    : content.height();
        const qreal maxWidth = caption ? content.width() - gap : content.width();

        qreal height = std::min(size, maxHeight);
        qreal width = height * ratio;
        if (width > maxWidth) {
            // Ширина не помещается: значок уменьшается, отношение картинки сохраняется.
            width = maxWidth;
            height = maxWidth / ratio;
        }

        if (left) {
            layout.icon = QRectF(content.left(), content.center().y() - height / 2.0, width, height);
            if (caption) layout.text = QRectF(layout.icon.right() + gap, content.top(),
                                               content.right() - layout.icon.right() - gap, content.height());
        } else {
            layout.icon = QRectF(content.center().x() - width / 2.0, content.top(), width, height);
            if (caption) {
                layout.text = height > 0 ? QRectF(content.left(), layout.icon.bottom() + gap, content.width(),
                                                   content.bottom() - layout.icon.bottom() - gap)
                                         : content;
            }
        }
    } else if (caption) {
        layout.text = content;
    }

    if (lines <= 0 || layout.text.isEmpty() || layout.lineHeight <= 0) return layout;

    // Больше строк, чем помещается по высоте, не берём: подпись не выходит за плитку.
    lines = std::min(lines,
                     static_cast<int>(std::floor((layout.text.height() + kEpsilon) / static_cast<qreal>(layout.lineHeight))));
    layout.lines = tileLines(metrics, text, layout.text.width(), lines);
    if (layout.lines.isEmpty()) return layout;

    // Область = занятая строками часть: блок строк по центру, если места больше.
    const qreal block = static_cast<qreal>(layout.lines.size()) * layout.lineHeight;
    const qreal top = layout.text.top() + std::max<qreal>(0.0, (layout.text.height() - block) / 2.0);
    layout.text = QRectF(layout.text.left(), top, layout.text.width(), block);
    return layout;
}

// ── миграция v1 → v2 (`zoneEditor:C5`) ───────────────────────────────────────
namespace {

inline const QString kScreenNone = QStringLiteral("none");
inline const QString kScreenLcd = QStringLiteral("lcd");
inline const QString kScreenTouch = QStringLiteral("touch");
inline const QString kNavPages = QStringLiteral("pages");
inline const QString kNavUnknown = QStringLiteral("unknown");

/// Правило C5: чем экран может показать список — по данным, а не по модели.
bool deriveScreenCapability(QJsonObject& remote) {
    QJsonObject capabilities = remote.value("capabilities").toObject();
    if (capabilities.contains("screen")) return false;

    const bool hasScreens = !remote.value("screens").toArray().isEmpty();
    const bool hasDisplay = remote.value("display").toObject().contains("rect");
    const QString value = capabilities.value("touch").toBool() ? kScreenTouch
                          : (hasScreens || hasDisplay ? kScreenLcd : kScreenNone);

    capabilities.insert("screen", value);
    remote.insert("capabilities", capabilities);
    return true;
}

/// Правило C5: pages — если листание есть в данных, иначе unknown (значений по модели нет).
bool deriveNavigation(QJsonObject& remote) {
    QJsonObject capabilities = remote.value("capabilities").toObject();
    if (capabilities.contains("navigation")) return false;

    bool paging = false;
    for (const auto& zone : remote.value("hardware").toObject().value("zones").toArray()) {
        const QString kind = zone.toObject().value("kind").toString();
        if (kind == QStringLiteral("PagePrev") || kind == QStringLiteral("PageNext")) {
            paging = true;
            break;
        }
    }
    if (!paging) {
        for (const auto& screen : remote.value("screens").toArray()) {
            for (const auto& cell : screen.toObject().value("cells").toArray()) {
                if (cell.toObject().contains("page")) {
                    paging = true;
                    break;
                }
            }
            if (paging) break;
        }
    }

    capabilities.insert("navigation", paging ? kNavPages : kNavUnknown);
    remote.insert("capabilities", capabilities);
    return true;
}

/// Правило C5: полосы `background.header|footer` становятся регионами; шапка закрепляется.
bool moveBackgroundBands(QJsonObject& remote) {
    QJsonArray screens = remote.value("screens").toArray();
    bool changed = false;

    for (int i = 0; i < screens.size(); ++i) {
        QJsonObject screen = screens[i].toObject();
        QJsonObject background = screen.value("background").toObject();
        QJsonObject regions = screen.value("regions").toObject();

        for (const char* band : {"header", "footer"}) {
            const QString key = QString::fromUtf8(band);
            if (!background.contains(key) || !background.value(key).isObject()) continue;

            QJsonObject region = background.value(key).toObject();
            if (key == QStringLiteral("header")) region.insert("pinned", true);
            regions.insert(key, region);
            background.remove(key);
            changed = true;
        }

        if (regions.isEmpty()) continue;
        screen.insert("background", background);
        screen.insert("regions", regions);
        screens[i] = screen;
    }

    if (changed) remote.insert("screens", screens);
    return changed;
}

/// Правило C5: зона плиток — это `regions.body.rect` (у экрана и у пульта).
bool bodyFromAreas(QJsonObject& remote) {
    bool changed = false;

    QJsonObject tiles = remote.value("tiles").toObject();
    if (tiles.contains("area")) {
        QJsonObject display = remote.value("display").toObject();
        QJsonObject regions = display.value("regions").toObject();
        regions.insert("body", QJsonObject{{"rect", tiles.value("area")}});
        display.insert("regions", regions);
        tiles.remove("area");
        remote.insert("display", display);
        remote.insert("tiles", tiles);
        changed = true;
    }

    QJsonArray screens = remote.value("screens").toArray();
    for (int i = 0; i < screens.size(); ++i) {
        QJsonObject screen = screens[i].toObject();
        QJsonObject grid = screen.value("grid").toObject();
        if (!grid.contains("area")) continue;

        QJsonObject regions = screen.value("regions").toObject();
        regions.insert("body", QJsonObject{{"rect", grid.value("area")}});
        grid.remove("area");
        screen.insert("grid", grid);
        screen.insert("regions", regions);
        screens[i] = screen;
        changed = true;
    }

    if (changed && !screens.isEmpty()) remote.insert("screens", screens);
    return changed;
}

/// Правило C5: `text` v1 (цвет подписи) переименовывается в `textColor`.
bool textToTextColour(QJsonObject& remote) {
    bool changed = false;

    QJsonArray screens = remote.value("screens").toArray();
    for (int i = 0; i < screens.size(); ++i) {
        QJsonObject screen = screens[i].toObject();

        for (const char* key : {"cell", "panel"}) {
            QJsonObject object = screen.value(key).toObject();
            if (!object.contains("text")) continue;
            object.insert("textColor", object.value("text"));
            object.remove("text");
            screen.insert(key, object);
            changed = true;
        }

        QJsonArray cells = screen.value("cells").toArray();
        for (int j = 0; j < cells.size(); ++j) {
            QJsonObject cell = cells[j].toObject();
            if (!cell.contains("text")) continue;
            cell.insert("textColor", cell.value("text"));
            cell.remove("text");
            cells[j] = cell;
            changed = true;
        }

        if (!cells.isEmpty()) screen.insert("cells", cells);
        screens[i] = screen;
    }

    if (changed && !screens.isEmpty()) remote.insert("screens", screens);
    return changed;
}

/**
 * @brief Правило C5: `id` зоны — канон словаря; ячейки, которые на неё ссылаются,
 *        переименовываются вместе с ней. Временные имена и имена вне словаря остаются.
 */
bool canonicalZoneNames(QJsonObject& remote) {
    std::map<QString, QString> renamed;

    QJsonObject hardware = remote.value("hardware").toObject();
    QJsonArray zones = hardware.value("zones").toArray();
    for (int i = 0; i < zones.size(); ++i) {
        QJsonObject zone = zones[i].toObject();
        const QString id = zone.value("id").toString();
        const std::string idText = id.toStdString();
        const auto canonical = harmony::canonicalKeyName(idText);
        if (!canonical) continue;
        const QString canonicalName =
            QString::fromUtf8((*canonical).data(), static_cast<int>((*canonical).size()));
        if (canonicalName == id) continue;

        renamed[id] = canonicalName;
        zone.insert("id", canonicalName);
        zones[i] = zone;
    }

    if (renamed.empty()) return false;

    hardware.insert("zones", zones);
    remote.insert("hardware", hardware);

    QJsonArray screens = remote.value("screens").toArray();
    for (int i = 0; i < screens.size(); ++i) {
        QJsonObject screen = screens[i].toObject();
        QJsonArray cells = screen.value("cells").toArray();
        for (int j = 0; j < cells.size(); ++j) {
            QJsonObject cell = cells[j].toObject();
            const QString button = cell.value("button").toString();
            const auto it = renamed.find(button);
            if (it == renamed.end()) continue;
            cell.insert("button", it->second);
            cells[j] = cell;
        }
        if (!cells.isEmpty()) screen.insert("cells", cells);
        screens[i] = screen;
    }

    if (!screens.isEmpty()) remote.insert("screens", screens);
    return true;
}

/// Правило C5: одинаковые регионы у всех экранов поднимаются в `display.regions`.
bool hoistCommonRegions(QJsonObject& remote) {
    const QJsonArray screens = remote.value("screens").toArray();
    if (screens.size() < 2) return false;

    QJsonObject display = remote.value("display").toObject();
    QJsonObject defaults = display.value("regions").toObject();
    QJsonArray updated = screens;
    bool changed = false;

    for (const char* key : {"header", "footer"}) {
        QJsonObject common;
        bool all = true;
        for (const auto& value : screens) {
            const auto regions = value.toObject().value("regions").toObject();
            const auto region = regions.value(key);
            if (!region.isObject()) {
                all = false;
                break;
            }
            if (common.isEmpty()) common = region.toObject();
            else if (common != region.toObject()) {
                all = false;
                break;
            }
        }
        if (!all || common.isEmpty()) continue;

        defaults.insert(QString::fromUtf8(key), common);
        for (int i = 0; i < updated.size(); ++i) {
            QJsonObject screen = updated[i].toObject();
            QJsonObject regions = screen.value("regions").toObject();
            regions.remove(QString::fromUtf8(key));
            screen.insert("regions", regions);
            updated[i] = screen;
        }
        changed = true;
    }

    if (!changed) return false;
    display.insert("regions", defaults);
    remote.insert("display", display);
    remote.insert("screens", updated);
    return true;
}

} // namespace

// ── регионы экрана (`zoneEditor:D1`) ─────────────────────────────────────────
namespace {

/// Три уровня региона: экран → дефолты пульта → полосы v1 в `background`.
struct RegionLevels {
    QJsonObject screen;   ///< `screen.regions`
    QJsonObject remote;   ///< `display.regions`
    QJsonObject legacy;   ///< `screen.background` (v1)

    std::array<const QJsonObject*, 3> all() const { return {&screen, &remote, &legacy}; }

    /// Первый уровень, где регион задан; `null` — региона нет.
    bool defined(const QString& name) const {
        for (const auto* level : all()) {
            if (!level->contains(name)) continue;
            return !level->value(name).isNull();
        }
        return false;
    }

    /// Значение региона на первом уровне, где оно есть (для `body` — сам регион или его `rect`).
    QJsonValue value(const QString& name) const {
        for (const auto* level : all()) {
            if (level->contains(name)) return level->value(name);
        }
        return QJsonValue();
    }

    /// Число региона по каскаду уровней; строка с числом — не значение.
    std::optional<qreal> numberOf(const QString& name, const QString& what) const {
        for (const auto* level : all()) {
            const auto region = level->value(name);
            if (!region.isObject()) continue;
            const auto value = number(region.toObject(), what);
            if (value) return value;
        }
        return std::nullopt;
    }

    /// Цвет региона по каскаду уровней; некорректный — не значение.
    std::optional<QColor> colourOf(const QString& name, const QString& what) const {
        for (const auto* level : all()) {
            const auto region = level->value(name);
            if (!region.isObject()) continue;
            const auto value = colour(region.toObject(), what);
            if (value) return value;
        }
        return std::nullopt;
    }

    std::optional<bool> flagOf(const QString& name, const QString& what) const {
        for (const auto* level : all()) {
            const auto region = level->value(name);
            if (!region.isObject()) continue;
            const auto value = flag(region.toObject(), what);
            if (value) return value;
        }
        return std::nullopt;
    }

    /// Строка региона по каскаду уровней; пустая строка — не значение.
    std::optional<QString> wordOf(const QString& name, const QString& what) const {
        for (const auto* level : all()) {
            const auto region = level->value(name);
            if (!region.isObject()) continue;
            const auto value = word(region.toObject(), what);
            if (value) return value;
        }
        return std::nullopt;
    }
};

/// Прямой прямоугольник `[x, y, w, h]`; значение не из четырёх чисел — пустой прямоугольник.
QRectF readRect(const QJsonValue& value) {
    const auto array = value.toArray();
    if (array.size() != 4) return {};
    for (const auto& item : array) {
        if (!item.isDouble()) return {};
    }
    return QRectF(array[0].toDouble(), array[1].toDouble(), array[2].toDouble(), array[3].toDouble());
}

/// Физическая зона мягких клавиш: каноническое имя `SoftLeftN` или `SoftRightN`.
bool sideButton(const QString& id, const QString& prefix) {
    if (!id.startsWith(prefix)) return false;
    const QString rest = id.mid(prefix.size());
    if (rest.isEmpty()) return false;
    for (const auto character : rest) {
        if (!character.isDigit()) return false;
    }
    return true;
}

} // namespace

ScreenRegions screenRegions(const QJsonObject& screen, const QJsonObject& remote) {
    ScreenRegions regions;

    const auto ref = screen.value("ref").toArray();
    if (ref.size() != 2) return regions;
    const qreal w = ref[0].toDouble();
    const qreal h = ref[1].toDouble();
    if (w <= 0 || h <= 0) return regions;

    const RegionLevels levels{screen.value("regions").toObject(),
                              remote.value("display").toObject().value("regions").toObject(),
                              screen.value("background").toObject()};

    // Размер региона решается только когда регион есть: `null` на уровне убирает его,
    // и значения нижних уровней к нему не применяются.
    auto heightOf = [&](const QString& name) -> qreal {
        if (!levels.defined(name)) return 0.0;
        return levels.numberOf(name, "height").value_or(0.0);
    };
    auto widthOf = [&](const QString& name) -> qreal {
        if (!levels.defined(name)) return 0.0;
        return levels.numberOf(name, "width").value_or(0.0);
    };

    const qreal headH = heightOf("header");
    const qreal footH = heightOf("footer");
    const qreal left = widthOf("left");
    const qreal right = widthOf("right");

    // Полосы, которые не помещаются в экран, — не регионы (то же правило, что у screenZones).
    if (headH < 0 || footH < 0 || headH + footH >= h) return regions;
    regions.any = levels.defined("header") || levels.defined("footer") || levels.defined("left")
               || levels.defined("right") || levels.defined("body");

    const qreal top = headH;
    const qreal bottom = h - footH;

    if (levels.defined("header")) regions.header = QRectF(0, 0, w, headH);
    if (levels.defined("footer")) regions.footer = QRectF(0, h - footH, w, footH);
    if (levels.defined("header")) {
        regions.headerPinned = levels.flagOf("header", "pinned").value_or(false);
        const auto col = levels.colourOf("header", "color");
        if (col) regions.headerColor = *col;
        regions.headerImage = levels.wordOf("header", "image").value_or(QString());
    }

    // Боковые регионы — между шапкой и подвалом; body — остаток между ними.
    if (levels.defined("left") && left > 0) {
        regions.left = QRectF(0, top, left, bottom - top);
        const auto col = levels.colourOf("left", "color");
        if (col) regions.leftColor = *col;
    }
    if (levels.defined("right") && right > 0) {
        regions.right = QRectF(w - right, top, right, bottom - top);
        const auto col = levels.colourOf("right", "color");
        if (col) regions.rightColor = *col;
    }

    // body — явный `rect` или `rect` самого региона, иначе остаток; зона плиток — тот же прямоугольник.
    const auto body = levels.defined("body") ? levels.value("body") : QJsonValue();
    const auto rect = body.isObject() ? readRect(body.toObject().value("rect")) : readRect(body);
    if (levels.defined("body") && !rect.isEmpty()) {
        regions.body = rect;
        regions.tiles = rect;
    } else if (bottom > top && w - left - right > 0) {
        regions.body = QRectF(left, top, w - left - right, bottom - top);
        regions.tiles = regions.body;
    }

    if (levels.defined("footer")) {
        const auto col = levels.colourOf("footer", "color");
        if (col) regions.footerColor = *col;
        regions.footerImage = levels.wordOf("footer", "image").value_or(QString());
    }

    const QJsonArray zones = remote.value("hardware").toObject().value("zones").toArray();
    for (const auto& zone : zones) {
        const QString id = zone.toObject().value("id").toString();
        const std::string idText = id.toStdString();
        const auto canonical = harmony::canonicalKeyName(idText);
        const QString name = canonical ? QString::fromUtf8((*canonical).data(), static_cast<int>((*canonical).size()))
                                       : id;
        if (sideButton(name, QStringLiteral("SoftLeft"))) ++regions.leftButtons;
        else if (sideButton(name, QStringLiteral("SoftRight"))) ++regions.rightButtons;
    }

    return regions;
}

bool migrateV1toV2(QJsonObject& remote) {
    if (remote.value("schemaVersion").toInt() == 2) return false;

    bool changed = false;
    // Каждое правило — своя функция (по тексту шага C5).
    changed |= deriveScreenCapability(remote);
    changed |= deriveNavigation(remote);
    changed |= moveBackgroundBands(remote);
    changed |= bodyFromAreas(remote);
    changed |= textToTextColour(remote);
    changed |= canonicalZoneNames(remote);
    changed |= hoistCommonRegions(remote);

    if (!changed) return false;
    remote.insert("schemaVersion", 2);
    return true;
}

} // namespace harmony::app::remoteSchema
