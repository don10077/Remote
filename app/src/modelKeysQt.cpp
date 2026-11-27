/**
 * @file modelKeysQt.cpp
 * @brief A1: имена зон вида `Key` и поля `key` ячеек экранов профиля для ядра.
 *
 * Ядро (`harmony::modelKeys()`, K4) не читает содержимое оформлений, поэтому имена собирает
 * приложение из снимка ресурсов. Порядок — тот же, что у ответа ядра: зоны в
 * порядке файла, затем ячейки экранов по фиксированной таблице ролей, ячейки по файлу.
 *
 * 27.11: правило порядка живёт в ядре (`harmony/core/profileKeys.h`), потому что консольная
 * утилита читает файл профиля сама и не имеет Qt-снимка. Здесь приложение передаёт ядру свой
 * снимок текстом — одно решение для приложения и для `harmony-cli`.
 *
 * Проверка «размер фото совпал с `hardware.size`» здесь не делается: фото нужно только для
 * показа. Для пульта, который `reload()` принял, она выполняется сама собой — `checkModel()`
 * отклоняет оформление с несовпавшим размером, и такой пульт не попадает в снимок.
 *
 * Проверки геометрии зоны (`rect` внутри фото, `radius`) здесь тоже нет: они нужны, чтобы
 * нарисовать зону. Решение о списке клавиш от них не зависит.
 */

#include "modelKeysQt.h"
#include "remoteResources.h"

#include "harmony/core/keyVocabulary.h"
#include "harmony/core/profileKeys.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <map>
#include <algorithm>
#include <string>
#include <vector>

namespace harmony::app {
namespace resources = remoteResources;

namespace {

/// Имена профиля через ядро: приложение даёт свой снимок текстом, порядок решает ядро.
harmony::ProfileNames namesOf(const QString& modelId) {
    const auto text = QJsonDocument(resources::remote(modelId)).toJson().toStdString();
    const auto names = harmony::profileNames(text);
    // Снимок `remote()` всегда объект профиля, поэтому отказ здесь невозможен. Если он всё
    // же случится, список остаётся пустым: ядро прочитает это как «профиля нет», а не как
    // «у модели клавиш нет» — список не будет назван исчерпывающим.
    return names ? *names : harmony::ProfileNames{};
}

} // namespace

harmony::ModelKeys modelKeysFor(const QString& modelId, const harmony::model::RemoteConfig* config) {
    const auto names = namesOf(modelId);
    // Пустой modelId — модель не выбрана: modelInfo() ничего не подставляет (Q11).
    return harmony::modelKeys(harmony::modelInfo(modelId.toStdString()), names.zones,
                              names.screenKeys, config);
}

QStringList modelKeyIds(const QString& modelId, const harmony::model::RemoteConfig* config) {
    QStringList names;
    for (const auto& key : modelKeysFor(modelId, config).keys)
        names.append(QString::fromStdString(key.name));
    return names;
}

QStringList dictionaryIdsForKind(harmony::PhysicalKind kind) {
    QStringList names;
    for (const auto& name : harmony::keyNamesForKind(kind))
        names.append(QString::fromUtf8(name.data(), static_cast<int>(name.size())));
    return names;
}

QStringList uiKeyIds(const QString& modelId, const harmony::model::RemoteConfig* config) {
    const auto keys = modelKeysFor(modelId, config);
    QStringList names;
    for (const auto& key : keys.keys)
        names.append(QString::fromStdString(key.name));
    // К4: словарь добавляется только там, где модели ответить нечем. Если бы здесь решал
    // «список пуст», имена конфигурации пропадали бы из списка.
    if (keys.vocabularyFallback)
        names += dictionaryIdsForKind(harmony::PhysicalKind::Key);
    return names;
}

QStringList groupedUiKeyIds(const QString& modelId, const harmony::model::RemoteConfig* config) {
    auto names = uiKeyIds(modelId, config);
    names.removeDuplicates();
    std::ranges::stable_sort(names, {}, [](const QString& name) {
        const auto* info = harmony::keyInfo(name.toStdString());
        return info ? static_cast<int>(info->category) : static_cast<int>(harmony::KeyCategory::Page) + 1;
    });
    return names;
}

} // namespace harmony::app
