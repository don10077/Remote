#pragma once

/**
 * @file remoteDiagnosis.h
 * @brief Отчёт диагностики пульта: что сняли, что записали и чем это кончилось.
 *
 * Здесь только сборка текста и сверка снятий — без окон и без связи с пультом,
 * чтобы формат отчёта можно было проверить тестами на данных, собранных в коде.
 */

#include "harmony/core/formats/remoteCapture.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

namespace harmony::app::diagnosis {

/// Один шаг прогона: что делали и чем кончилось.
struct Step {
    QString time;   ///< Местное время шага, «12:10:33»
    QString name;   ///< «Read configuration»
    QString result; ///< «ok: 123456 bytes, 2.4 s»
    bool ok = false;
};

/// Что попадает в diagnostics.txt.
struct Report {
    QString started;   ///< Когда начали, ISO 8601 с часовым поясом
    QString program;   ///< Версия программы
    QString os;        ///< Система
    QString qt;        ///< Версия Qt
    QString model;     ///< Что выбрано в окне: automatic detection либо id модели
    QString identity;  ///< Поля опознания подключённого пульта или пусто
    QStringList usb;   ///< Перечень USB HID-устройств Logitech
    QList<Step> steps; ///< Шаги по порядку
    QStringList files; ///< Сохранённые файлы: имя, размер, SHA-256
    QString journal;   ///< Путь к журналу программы
    QString result;    ///< Итог прогона
};

/// @return Текст diagnostics.txt: шапка, USB, опознание, шаги, файлы, итог.
[[nodiscard]] QString text(const Report& report);

/**
 * @brief Имя файла прогона: «Harmony-665-20261215-121033-before.remote.json».
 * @param modelId id модели; пусто — «remote».
 * @param now Момент снятия (местное время).
 * @param stage «before», «after» или «backup».
 * @param suffix Расширение с точкой: «.remote.json» или «.EZHex».
 */
[[nodiscard]] QString fileName(const QString& modelId, const QDateTime& now, const QString& stage,
                               const QString& suffix);

/// @return Строка отчёта о файле: «имя — 1234 bytes, SHA-256 …».
[[nodiscard]] QString fileLine(const QString& name, qint64 size, const QString& sha256);

/// Итог сверки двух снятий.
struct Match {
    bool sameData = false; ///< Байты конфигурации совпали
    QString detail;        ///< Построчное пояснение для отчёта
};

/// @brief Сверяет опознание и SHA-256 данных до записи и после неё.
[[nodiscard]] Match compare(const formats::RemoteCapture& before, const formats::RemoteCapture& after);

} // namespace harmony::app::diagnosis
