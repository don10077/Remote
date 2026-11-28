#pragma once

#include <QLocalServer>
#include <QLockFile>
#include <QString>

#include <functional>

namespace harmony::app {

/// Занимает право открыть окно или передаёт запрос активации владельцу.
class SingleInstance final {
public:
    enum class Start { Primary, Forwarded, Unavailable };

    /// @param lockPath Абсолютный путь блокировки в каталоге пользователя.
    explicit SingleInstance(const QString& lockPath);

    /// @param activate Действие первого экземпляра при повторном запуске.
    /// @return Роль этого процесса или ошибка локального соединения.
    [[nodiscard]] Start start(const std::function<void()>& activate);

    /// Закрывает соединение и освобождает блокировку перед перезапуском.
    void release();

private:
    QLockFile lock_;
    QLocalServer server_;
    QString endpoint_;
};

} // namespace harmony::app
