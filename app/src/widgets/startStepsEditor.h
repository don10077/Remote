#pragma once

/**
 * @file startStepsEditor.h
 * @brief Вкладка «Действия при запуске»: команды, паузы и повторы после входов.
 *
 * Показывает шаги активности, которые не являются выбором входа (они задаются на
 * вкладке состава). Шаги идут по порядку и выполняются после переключения входов.
 */

#include "harmony/core/macro.h"
#include "harmony/core/model/remoteConfig.h"

#include <QWidget>

#include <string>
#include <vector>

class QListWidget;

namespace harmony::app {

/// Список дополнительных шагов запуска активности.
class StartStepsEditor final : public QWidget {
    Q_OBJECT

public:
    /**
     * @brief Создаёт редактор.
     * @param config Конфигурация: устройства и их команды.
     * @param parent Родительское окно.
     */
    explicit StartStepsEditor(const model::RemoteConfig& config, QWidget* parent = nullptr);

    /// Заменяет шаги; редактор снова считается неизменённым.
    void setSteps(Macro steps);

    /// Ограничивает шаги устройствами активности; шаги остальных устройств убираются.
    void setDevices(std::vector<std::string> ids);

    /// @return Текущие шаги по порядку.
    [[nodiscard]] Macro steps() const { return steps_; }

    /// @return true, если пользователь добавил, удалил или переставил шаг.
    [[nodiscard]] bool changed() const { return changed_; }

signals:
    /// Шаги изменились.
    void edited();

private:
    /// Перерисовывает список; @p select — строка, которую выделить.
    void fillList(int select);

    /// @return Шаг словами: «Телевизор · Power (hold)», «Пауза 1000 мс».
    [[nodiscard]] QString stepText(const MacroStep& item) const;

    /// Окно «Добавить команду»: устройство, команда, hold, повторы, пауза.
    void addCommand();

    const model::RemoteConfig& config_;
    Macro steps_;
    QListWidget* list_ = nullptr;
    std::vector<std::string> devices_; ///< Устройства активности; пусто — все
    bool changed_ = false;
};

} // namespace harmony::app
