#pragma once

#include <QHash>
#include <QIcon>
#include <QPixmap>
#include <QString>

namespace harmony::app {

/**
 * Картинка значка устройства (res/device_icons) по типу устройства из конфига,
 * например "Television". Набор — артворк Logitech из прошивок 900/1100 (см. NOTICE.md
 * в папке); тип без файла даёт пустой значок, и плитка рисуется без картинки.
 * @param type тип устройства из конфигурации пульта
 */
inline QPixmap devicePixmap(const QString& type) {
    static QHash<QString, QPixmap> cache;
    auto it = cache.find(type);
    if (it == cache.end()) {
        it = cache.insert(type, QPixmap(QStringLiteral(":/res/device_icons/") + type
                                        + QStringLiteral(".png")));
    }
    return it.value();
}

/** То же, что devicePixmap, но как QIcon: для списков, панелей и диалогов. */
inline QIcon deviceIcon(const QString& type) {
    return QIcon(devicePixmap(type));
}

} // namespace harmony::app
