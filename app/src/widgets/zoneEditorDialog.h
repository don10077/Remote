#pragma once

/**
 * @file zoneEditorDialog.h
 * @brief Редактор зон пультов в profile.json: зоны корпуса (`hardware.zones`), ячейки экранов
 *        (`screens[].cells`), рамка экрана (`display.rect`).
 *
 * Слева холст (ZoneCanvas) с фото модели, справа список зон, свойства выделенной зоны
 * и замечания проверки. Правки идут через общую историю отмены модели; сохранение
 * заменяет в файлах папки ресурсов только изменённые фрагменты (zoneEditing) и просит
 * владельца перечитать ресурсы сигналом resourcesSaved().
 */

#include "zoneCanvas.h"

#include <QDialog>
#include <QHash>
#include <QLabel>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QPixmap>
#include <QRectF>
#include <QSet>
#include <QSizeF>
#include <QStringList>
#include <QUndoStack>

#include <functional>
#include <optional>

class QAction;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QFormLayout;
class QGroupBox;
class QLineEdit;
class QListWidget;
class QProcess;
class QPushButton;
class QSpinBox;
class QToolButton;

namespace harmony::app {

/**
 * @brief Подпись в одну строку: длинный текст сокращается многоточием.
 *
 * Нужна для строки состояния редактора: высота окна не меняется от длины
 * текста, а полный текст остаётся во всплывающей подсказке.
 */
class ElidedLabel final : public QLabel {
    Q_OBJECT

public:
    explicit ElidedLabel(QWidget* parent = nullptr);

    /// Задать полный текст; на экране он сокращается по ширине подписи.
    void setFullText(const QString& text);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    /// Пересчитать видимый текст под текущую ширину.
    void elide();

    QString full_;
};

class ZoneEditorDialog final : public QDialog {
    Q_OBJECT

public:
    /// Содержимое слоя: зоны и рамка экрана (рамка есть только у корпуса).
    struct State {
        QJsonArray zones;
        std::optional<QRectF> screen; ///< корпус: область экрана на фото; экран: зона плиток (`grid.area`)
        qreal gap = zoneEditing::kDefaultGap; ///< зазор плиток экрана (`grid.gap`); у корпуса не используется
        bool ownArea = false; ///< у экрана своя зона плиток (`grid.area`), иначе общая зона пульта (`tiles.area`)
        bool operator==(const State&) const = default;
    };

    /**
     * @brief Открыть редактор на модели.
     * @param model id модели; неизвестная — первая из списка.
     */
    explicit ZoneEditorDialog(const QString& model, QWidget* parent = nullptr);
    /// Останавливает незавершённое распознавание авто-зон.
    ~ZoneEditorDialog() override;

    /**
     * @brief Поставить слою состояние из истории правок и показать этот слой.
     * @param layerKey Ключ слоя (Layer::key).
     */
    void applyState(const QString& layerKey, const State& state);

    /// Точечная правка profile.json: путь ключей и новое значение (`Undefined` — удалить ключ).
    struct RegionChange {
        QStringList keys; ///< путь от корня файла или от экрана (`screenId`)
        QJsonValue value;
    };

    /**
     * @brief Применить набор точечных правок к черновику модели (UI6 п. 5, отложенная запись).
     *
     * Применяется командами истории `RegionCommand`: redo — правки `after`, undo — `before`.
     * Файл не пишется: правки ложатся в память (`remote_` либо экран слоя), попадают в
     * отложенные правки `pending_` и пишутся в `profile.json` при «Сохранить изменения»
     * (вместе с правками зон). Значение, совпадающее с файлом, из `pending_`
     * убирается, поэтому отмена всей команды не делает модель «грязной».
     * @param screenId Экран внутри `profile.json`; пусто — от корня (уровень пульта).
     * @param changes Правки по порядку.
     */
    void applyRegionChanges(const QString& screenId, const QList<RegionChange>& changes);

signals:
    /// Файлы ресурсов записаны: их нужно перечитать.
    void resourcesSaved();

public slots:
    /// Закрытие (Esc, крестик, «Закрыть») с вопросом о несохранённых правках.
    void reject() override;

private:
    /// Слой разметки: корпус либо одна раскладка экрана модели.
    struct Layer {
        QString key;       ///< "body" или id раскладки при загрузке; не меняется до перезагрузки модели
        QString layout;    ///< id экрана в profile.json (у черновика — его временный ключ); пусто у корпуса
        QStringList modes; ///< режимы экрана модели, показывающие эту раскладку
        QString caption;
        QString role;       ///< роль экрана из profile.json
        /// Экран из profile.json без `cells` (ячейки — в current); у черновика — оформление образца.
        QJsonObject screen;
        bool draft = false; ///< новый экран, ещё не записанный в profile.json (живёт только в редакторе)
        QSizeF ref;        ///< единицы слоя: размер фото или `ref` раскладки
        State original;    ///< как в файле
        QList<QByteArray> originalText; ///< исходный текст зон `original` (пусто — не разобран)
        State current;
        [[nodiscard]] bool body() const { return key == QLatin1String("body"); }
    };
    enum class Align { Left, Right, Top, Bottom, CentreX, CentreY, Width, Height };

    /// Одно поле содержимого плитки (`V6c`): значение, подпись источника и кнопка «Сбросить».
    enum class TileLevel { Zone, Screen, Remote };
    struct ContentField {
        TileLevel level = TileLevel::Zone;
        QString key;                       ///< ключ схемы: content, iconPosition, iconSize, textLines, textAlign, textSize
        QComboBox* box = nullptr;          ///< список значений; пусто — число
        QDoubleSpinBox* number = nullptr;  ///< `iconSize`: доля меньшей стороны плитки
        QSpinBox* pixels = nullptr;        ///< `textSize`: размер текста в пикселях (шаг `V6f`)
        QLabel* source = nullptr;          ///< откуда значение: ячейка, экран, пульт, группа или дефолт
        QToolButton* reset = nullptr;      ///< «Сбросить» — убирает ключ из ячейки
        QWidget* row = nullptr;            ///< строка формы: прячется, когда выбрана не экранная ячейка
        bool anyScreenCell = false;        ///< видно и у подписи, а не только у плитки (`textSize`)
    };

    /// Поле группы «Плитки» (UI7): поле значения (строка или список `imageFit`), подпись
    /// «откуда значение» и «Сбросить»; уровень задаёт вкладка.
    struct TileStyleField {
        QString key;                   ///< color, border, textColor, image, imageFit
        TileLevel level = TileLevel::Zone;
        QLineEdit* edit = nullptr;
        QComboBox* box = nullptr;
        QLabel* source = nullptr;
        QToolButton* reset = nullptr;
        QWidget* row = nullptr;        ///< строка формы целиком
    };

    /// Прочитать модель (remoteResources::readRemote); false — модель не прочитана, прежнее состояние сохранено.
    /// @param keepHistory Не очищать историю правок: так делают записи регионов (UI6),
    ///        потому что команда истории выполняется во время самой записи.
    bool loadModel(const QString& model, bool keepHistory = false);
    /**
     * @brief Перечитать снимок ресурсов и модель, показать слой.
     * @param target Слой (Layer::key), который показать; не найден — корпус.
     * @param keepDrafts Вернуть черновик нового экрана (он живёт только в редакторе).
     * @param keepHistory Не очищать историю правок (см. loadModel).
     */
    void reloadModel(QString target, bool keepDrafts = true, bool keepHistory = false);
    /// Текст файла папки ресурсов, а если его нет — из загруженного снимка.
    static QByteArray readResource(const QString& relative);
    /// `remotes/<id>/profile.json` открытой модели, путь от корня папки ресурсов.
    [[nodiscard]] QString remotePath() const;
    /// Перевести старый `remote.json` модели на `profile.json` перед первой записью (V0).
    bool adoptProfileFile();

    /**
     * @brief V4.1: скопировать папку образца и заменить в ней id (действием вкладки «Пульт»).
     *
     * Файл модели создаёт первое сохранение (решение владельца 02.12): редактор при выборе
     * модели ничего не пишет. Существующий файл не перезаписывается.
     */
    void createProfileFromSample();
    /// Файла нет — создать его по структуре заготовки перед записью; false — ошибка показана.
    bool ensureProfileFile();
    /// Действие доступно, только когда файла профиля у модели нет.
    void refreshProfileActions();

    [[nodiscard]] bool hasLayer() const { return current_ >= 0 && current_ < layers_.size(); }
    Layer& layer() { return layers_[current_]; }
    const Layer& layer() const { return layers_[current_]; }
    [[nodiscard]] QJsonObject zoneAt(int item) const;
    [[nodiscard]] QString uniqueId(const QString& base, const QSet<QString>& taken) const;
    [[nodiscard]] QSet<QString> idsOf(const QJsonArray& zones) const;
    [[nodiscard]] QList<zoneEditing::Issue> issuesOf(const Layer& layer) const;
    /// Строки зон для записи: неизменённые зоны — исходным текстом.
    [[nodiscard]] static QList<QByteArray> linesOf(const Layer& layer);
    /// Есть несохранённые правки: изменённые слои зон или отложенные правки полей (`pending_`).
    [[nodiscard]] bool isDirty() const;

    void showLayer(int index, bool keepView = false);
    /// Перерисовать подложку холста реальным видом экрана с несохранёнными правками зон и полей.
    void updateScreenBackdrop();
    void refreshAll();
    void refreshList();
    void syncListSelection();
    void refreshProperties();
    void refreshContext();
    void refreshCheck();
    /// Обновить вкладку «Пульт»: название, подключение, формат, касания, плитки.
    void refreshRemote();
    void updateTitle();
    void note(const QString& text);

    /// Записать правку в историю: before — текущее состояние слоя.
    void edit(const QString& text, const State& after, const QString& mergeKey = {});
    /// Одна правка состояния слоя: ключ слоя и состояние до/после.
    struct LayerChange {
        QString key;
        State before;
        State after;
    };
    /**
     * @brief Записать состояния нескольких слоёв одной отменяемой записью (макросе истории).
     *
     * Так делают общие правки всех экранов (служебные надписи, общая зона плиток):
     * отмена возвращает каждый слой его прежнему состоянию.
     * @param text Подпись в истории.
     * @param changes Правки по слоям; пустой список — записи нет.
     * @param mergeKey Ключ слива подряд идущих правок (пусто — не сливать).
     */
    void editLayers(const QString& text, const QList<LayerChange>& changes, const QString& mergeKey = QString());
    void onCanvasGeometry(const QString& text, const QString& mergeKey);
    void onListSelection();
    void onModelChosen(int index);

    void addZone(const std::optional<QRectF>& drawn);
    /**
     * @brief Распознать кнопки на фото (tools/autoZones.py) и добавить зоны в слой корпуса.
     *
     * Скрипт запускается асинхронно: окно не блокируется, повторное нажатие кнопки отменяет
     * распознавание. Если распознавание уже идёт, вызов его останавливает.
     */
    void runAutoZones();
    /// Запустить следующий интерпретатор из autoAttempts_; список пуст — сообщить, что Python не найден.
    void startAutoZones();
    /// Остановить распознавание: процесс завершается, его результат не применяется.
    void stopAutoZones();
    /// Вернуть кнопке «Авто-зоны» обычный вид после завершения или отмены.
    void resetAutoAction();
    /**
     * @brief Добавить в корпус зоны из вывода скрипта.
     * @param output JSON-массив рамок (stdout `autoZones.py --json`).
     */
    void applyAutoZones(const QByteArray& output);
    /// Выделить все зоны текущего слоя (Ctrl+A).
    void selectAll();
    void duplicateZones();
    void removeZones();
    void copyZones();
    void pasteZones();
    void align(Align how);
    void setScreenArea(bool on);
    void applyRect();
    void applyId();
    void applyKind(int index);
    void applyRadius(double value);
    /// Применить роль подложки `ScreenPanel` (band, oval, side) из списка.
    void applyPanelRole(int index);
    /// Применить или сбросить поле на том уровне, где оно показано.
    void applyContentField(const ContentField& field, bool reset = false);
    /// Обновить общие параметры плиток и отдельные поля надписей.
    void refreshContentFields(const QJsonObject& zone);
    /// Строки группы «Плитки» (UI7) в форму `form`: «заливка/рамка/подпись/картинка/вписать
    /// картинку» с подписями источников и «Сбросить». Имена виджетов — `prefix` + ключ;
    /// уровень записи задаёт вкладка (правило Р2); строки добавляются в `fields`.
    void addTileStyleRows(QFormLayout* form, const QString& prefix, TileLevel level,
                          QList<TileStyleField>& fields);
    /// Подпись плитки или цвет боковой надписи.
    void applyZoneWord(const QString& key, const QString& value);
    /// Заполнить поля трёх групп «Плитки» и подписи источников (UI7): зовётся из refreshAll().
    void refreshTileStyles();
    /// Применить действие экранной зоны из обычных полей формы.
    void applyAction();

    /// Сохранить все изменённые слои модели; false — отменено или ошибка (показана).
    bool save();
    /// Обновить вкладку «Экраны»: список экранов модели и параметры открытого экрана.
    void refreshScreens();
    /// Показать раздел вкладки «Экраны» (0 — Макет, 1 — Вид, 2 — Надписи, 3 — Плитки, 4 — Ячейка).
    void showScreenSection(int index);
    /// Кнопка раздела «Ячейка» видна, только пока на экране выделена ячейка; пропавший раздел закрывается.
    void updateScreenSections();
    /// У открытого экрана есть свои ключи вида плиток (`cell`: заливка, рамка, текст, картинка).
    [[nodiscard]] bool hasOwnTileStyle() const;
    /// Все ключи оформления, которые сбрасываются при переходе к общему виду.
    QStringList tileStyleKeys() const;
    /// Флажок «свой вид плиток на этом экране»: снятие убирает ключи `cell` экрана одной отменяемой записью.
    void toggleOwnTiles(bool on);
    /// Показать рядом нужные поля вида плиток и шапки/подвала: свои у экрана или общие пульта.
    void refreshScopeGroups();
    /// Правка текста profile.json: текущий текст (в текущей схеме) → новый; nullopt — структура не распознана.
    using TextChange = std::function<std::optional<QByteArray>(const QByteArray&)>;
    /**
     * @brief Записать структуру profile.json и перечитать модель (создание/удаление экрана).
     *
     * Несохранённые правки зон — сначала вопрос (сохранить, отбросить, отмена). Правка
     * применяется к тексту файла на диске в текущей схеме (remoteResources::currentSchema),
     * поэтому внешние изменения не теряются, а файл старой схемы записывается в новой.
     * Отложенные правки полей (`pending_`) ложатся в текст перед структурной правкой
     * и записываются вместе с ней: перечитывание модели после записи их не потеряет.
     * @param change Правка текста.
     * @param target Слой (Layer::key), который показать после перезагрузки; пусто — корпус.
     * @param keepDrafts Вернуть черновик нового экрана после перезагрузки.
     * @param keepHistory Не очищать историю правок.
     * @return false — отменено или ошибка (показана).
     */
    bool modifyRemote(const TextChange& change, QString target, bool keepDrafts = true, bool keepHistory = false);
    /// Отложенная точечная правка profile.json: экран (пусто — уровень пульта), путь ключей, значение.
    struct PendingEdit {
        QString screenId;
        QStringList keys;
        QJsonValue value; ///< `Undefined` — удалить ключ
    };
    /// Ключ строки `pending_`: правки разных путей не смешиваются, повторная запись заменяет прежнюю.
    [[nodiscard]] static QString pendingKey(const QString& screenId, const QStringList& keys) {
        QString key = screenId;
        for (const QString& part : keys) {
            key += QLatin1Char('\x1f');
            key += part;
        }
        return key;
    }
    /// Значение пути ключей так, как его записал файл (для решения «править или убрать из pending_»).
    [[nodiscard]] QJsonValue originalValueFor(const QString& screenId, const QStringList& keys) const;
    /// Значение поля пульта: отложенная правка (в файл — при «Сохранить изменения»), отменяемая.
    void setRemoteField(const QStringList& keys, const QJsonValue& value);
    /// Значение поля открытого экрана: отложенная правка (у черновика — только в памяти), отменяемая.
    void setScreenField(const QStringList& keys, const QJsonValue& value);
    /**
     * @brief Правка поля региона пульта `display.regions.<band>` одной отменяемой записью (UI6).
     * @param band `header` или `footer`.
     * @param suffix Путь внутри региона: `height`, `color`, `image`, `pinned`; пусто — весь регион.
     * @param value Новое значение (`Undefined` — удалить ключ; при пустом suffix — регион).
     * @param text Подпись команды истории.
     */
    void setRemoteBandField(const QString& band, const QStringList& suffix, const QJsonValue& value,
                            const QString& text);
    /**
     * @brief Правка поля «своего» региона экрана `screen.regions.<band>` (UI6).
     *
     * Первая запись при существующей v1-полосе `screen.background.<band>` переносит весь объект
     * полосы в `regions` как есть (без подмены `pinned`) и убирает v1-ключ; дальше правится ключ
     * внутри `regions`. Значение `Undefined` при пустом suffix убирает регион целиком.
     * @param band `header` или `footer`.
     * @param suffix Путь внутри региона.
     * @param value Новое значение.
     * @param text Подпись команды истории.
     */
    void setScreenBandField(const QString& band, const QStringList& suffix, const QJsonValue& value,
                            const QString& text);
    /// Флажок «своя шапка/подвала на этом экране» (UI6 п. 2): сам ключ не создаёт и не удаляет;
    /// снятие флажка удаляет оба ключа экрана (`regions` и v1 `background`) отменяемой записью.
    void toggleOwnBand(bool header, bool on);
    /// Включает поля «своей» шапки/подвала по состоянию их флажков (UI6 п. 2).
    void refreshBandFields();
    /// Показать на экране вводимый цвет поля экрана, не записывая файл; некорректный цвет не показывается.
    void previewScreenField(const QStringList& keys, const QString& text);
    /// Показать на экране вводимый цвет плиток пульта (`tiles.<key>`), не записывая файл.
    void previewTiles(const QString& key, const QString& text);
    /// Значение поля цвета: пусто — Undefined (удалить ключ); nullopt — цвет некорректен (замечание показано).
    std::optional<QJsonValue> colourValue(QLineEdit* input);
    /// Значение поля картинки: путь от папки ресурсов; nullopt — файла нет (замечание показано).
    std::optional<QJsonValue> imageValue(QLineEdit* input);
    /// Выбрать картинку в папке ресурсов и записать её путь в поле; false — отменено или файл вне папки.
    bool browseImage(QLineEdit* input);
    /// Разложить плитки открытого экрана сеткой из полей «колонки × ряды» и «зазор».
    void applyGrid();
    /**
     * @brief Разложить плитки открытого экрана сеткой одной отменяемой правкой.
     * @param gap Зазор между плитками и от краёв области плиток, в единицах `ref`.
     */
    void arrange(int cols, int rows, qreal gap, const QString& text, const QString& mergeKey);
    /**
     * @brief Состояние экрана с плитками, разложенными сеткой внутри зоны.
     * @param area Зона плиток; плитки отступают от её краёв и друг от друга на `gap`.
     * @return Новое состояние: лишние плитки убраны, недостающие добавлены, служебные зоны не тронуты.
     */
    [[nodiscard]] State laidOut(const State& state, int cols, int rows, qreal gap, const QRectF& area) const;
    /**
     * @brief Показать или убрать служебную надпись на открытом экране (вкладка «Экраны»).
     *
     * Флажок добавляет ячейку `ScreenLabel` открытому экрану (или убирает с него): настройка
     * по-экранно (решение владельца 08.12.2026, уточнение 08.12). Правка отменяемая одной записью.
     * @param index Номер элемента в списке `serviceItems()`.
     */
    void setServiceScreen(int index, bool on);
    /// Копия флажков и полей надписей открытого экрана на все экраны (п. 2.4 владельца
    /// 08.12.2026: значения задаются сразу для всех; исключения — правка на конкретном экране).
    void applyServicesToAll();
    /**
     * @brief Положение служебной надписи открытого экрана: поля — единицы этого экрана.
     * @param index Номер элемента в списке `serviceItems()`.
     */
    void setServicePlace(int index);
    /**
     * @brief Размер шрифта служебной надписи открытого экрана.
     *
     * Пишет `textSize` ячейке `ScreenLabel` (каскад `resolveFont`: ячейка главнее общего
     * `fonts` пульта); 0 — авто, размер подбирается по прямоугольнику ячейки.
     * @param index Номер элемента в списке `serviceItems()`.
     */
    void setServiceSize(int index);
    /// Флажки, поля положения и размера служебных надписей открытого экрана («Экраны»).
    void refreshServices();
    /// Своя зона плиток у открытого экрана (on) либо общая зона пульта; отменяемая правка.
    void setOwnArea(bool on);
    /**
     * @brief Общая зона плиток пульта: зона первого экрана без своей зоны (черновики не в счёт).
     * @param original Как в файле (true) или с правками.
     * @param skip Экран, который не учитывать.
     */
    [[nodiscard]] std::optional<QRectF> commonArea(bool original, int skip = -1) const;
    /// Состояние после правки: если зона плиток сдвинута, плитки разложены в ней той же сеткой.
    [[nodiscard]] State followArea(const Layer& layer, State next) const;
    /// Начать новый экран: черновик сразу показывается на холсте, параметры правятся вживую.
    void beginNewScreen();
    /// Оставить в списке типов только экраны, которых у пульта ещё нет.
    void updateRoleChoices();
    /// Записать черновик нового экрана в profile.json.
    void createNewScreen();
    /// Отбросить черновик нового экрана.
    void cancelNewScreen();
    /// Удалить экран, который сейчас открыт в редакторе.
    void removeScreen();
    /// Нет несохранённых правок либо пользователь их сохранил или отбросил.
    bool confirmDiscard();

    QString model_;
    QString modelName_;
    QPixmap photo_;
    QSizeF photoSize_;
    QSet<QString> modes_;     ///< режимы экрана модели (для `goto`)
    QList<Layer> layers_;     ///< [0] — корпус, далее экраны
    int current_ = -1;
    /// Тексты файлов на момент загрузки/сохранения: для обнаружения правки извне.
    QHash<QString, QByteArray> files_;
    /// Откуда прочитан профиль: `profile.json` или старый `remote.json`; запись всегда в profile.json (V0).
    QString profileSource_;
    QUndoStack undo_;

    ZoneCanvas* canvas_ = nullptr;
    QComboBox* modelBox_ = nullptr;
    QComboBox* layerBox_ = nullptr;
    std::optional<QRectF> previousScreen_; ///< Рамка до отключения экрана.
    QCheckBox* screenCheck_ = nullptr;
    QListWidget* screenList_ = nullptr;      ///< экраны модели (вкладка «Экраны»)
    QComboBox* roleBox_ = nullptr;           ///< роль нового экрана
    QPushButton* addScreenButton_ = nullptr;
    QWidget* draftPanel_ = nullptr;          ///< кнопки «Создать»/«Отмена» черновика
    int draftSerial_ = 0;                    ///< номер для уникального ключа черновика (история правок ссылается на ключ)
    QSpinBox* arrangeColsBox_ = nullptr;     ///< колонок плиток открытого экрана
    QSpinBox* arrangeRowsBox_ = nullptr;     ///< рядов плиток открытого экрана
    QPushButton* removeScreenButton_ = nullptr;
    QDoubleSpinBox* gapBox_ = nullptr;          ///< grid.gap открытого экрана
    QLineEdit* backgroundColorEdit_ = nullptr;  ///< background.color
    QLineEdit* backgroundImageEdit_ = nullptr;  ///< background.image
    QDoubleSpinBox* headerHeightBox_ = nullptr; ///< background.header.height; 0 — шапки нет
    QLineEdit* headerColorEdit_ = nullptr;      ///< background.header.color; пусто — прозрачная
    QLineEdit* headerImageEdit_ = nullptr;      ///< background.header.image; картинка главнее цвета
    QDoubleSpinBox* footerHeightBox_ = nullptr; ///< background.footer.height; 0 — подвала нет
    QLineEdit* footerColorEdit_ = nullptr;      ///< background.footer.color; пусто — прозрачный
    QLineEdit* footerImageEdit_ = nullptr;      ///< background.footer.image; картинка главнее цвета
    QLineEdit* panelColorEdit_ = nullptr;       ///< panel.color
    QLineEdit* panelTextEdit_ = nullptr;        ///< panel.text
    QCheckBox* centerLastRowCheck_ = nullptr;   ///< centerLastRow
    QCheckBox* ownAreaCheck_ = nullptr;         ///< своя зона плиток у открытого экрана
    QCheckBox* ownHeaderCheck_ = nullptr;       ///< «своя шапка на этом экране»: поля пишут в `screen.regions.header`
    QCheckBox* ownFooterCheck_ = nullptr;       ///< «свой подвал на этом экране»: поля пишут в `screen.regions.footer`
    QList<QWidget*> ownHeaderFields_;           ///< поля группы «Шапка»: включены при поставленном ownHeaderCheck_
    QList<QWidget*> ownFooterFields_;           ///< поля группы «Подвал»: включены при поставленном ownFooterCheck_
    QList<QWidget*> ownHeaderRows_;             ///< строки группы «Шапка» целиком: видны только при ownHeaderCheck_
    QList<QWidget*> ownFooterRows_;             ///< строки группы «Подвал» целиком: видны только при ownFooterCheck_
    QHash<QString, QSet<QString>> bandIntent_;  ///< флажок «своя полоса» поставлен, но ключа ещё нет:
                                                ///< экран (Layer::key) → полосы (`header`/`footer`).
                                                ///< Каждую запись поля модель перечитывается, и состояние
                                                ///< флажков выводится из ключей заново — намерение держим здесь.
    /// Служебная надпись открытого экрана (решение владельца 08.12.2026, уточнение 08.12):
    /// настройка по-экранно, флажок — в заголовке группы «Служебные надписи».
    struct ServiceControls {
        QCheckBox* check = nullptr;      ///< показать/убрать надпись на открытом экране
        QDoubleSpinBox* x = nullptr;     ///< поля положения: X, Y, W, H в единицах `ref` экрана
        QDoubleSpinBox* y = nullptr;
        QDoubleSpinBox* w = nullptr;
        QDoubleSpinBox* h = nullptr;
        QSpinBox* size = nullptr;        ///< `textSize` ячейки надписи: 0 — авто (общий `fonts`)
        QWidget* row = nullptr;          ///< строка положения и размера: видна при поставленном флажке
    };
    QList<ServiceControls> serviceControls_; ///< служебные надписи: заголовок, номер страницы, часы, батарея
    QLabel* screenHint_ = nullptr;              ///< что из оформления экрана перекрыто картинками
    QList<QGroupBox*> screenGroups_;            ///< группы экрана: включены, пока на холсте экран (кроме «Экрана»)
    // Вкладка «Экраны»: разделы-переключатель (вариант A, решение владельца 08.12.2026).
    QList<QWidget*> screenPages_;               ///< страницы разделов: видна одна, по номеру кнопки
    QList<QPushButton*> sectionButtons_;        ///< кнопки сегментов; последняя («Ячейка») — по выделению
    int sectionIndex_ = 0;                      ///< открытый раздел
    QGroupBox* screenRoleGroup_ = nullptr;      ///< «Экран»: тип и кнопки черновика, видна только у черновика
    QGroupBox* screenTilesGroup_ = nullptr;     ///< вид плиток этого экрана (`cell` экрана)
    QGroupBox* remoteTilesGroup_ = nullptr;     ///< вид плиток всех экранов (`tiles`)
    QGroupBox* remoteHeaderGroup_ = nullptr;    ///< общая шапка пульта: видна, пока у экрана нет своей
    QGroupBox* remoteFooterGroup_ = nullptr;    ///< общий подвал пульта: видна, пока у экрана нет своего
    QCheckBox* ownTilesCheck_ = nullptr;        ///< «свой вид плиток на этом экране»
    QSet<QString> ownTilesIntent_;              ///< экраны (Layer::key), где флажок поставлен, а ключей ещё нет
    // Вкладка «Пульт»: общие шапка и подвал пульта (`display.regions.header|footer`, UI6).
    QDoubleSpinBox* remoteHeaderHeightBox_ = nullptr;
    QLineEdit* remoteHeaderColorEdit_ = nullptr;
    QLineEdit* remoteHeaderImageEdit_ = nullptr;
    QCheckBox* remoteHeaderPinnedCheck_ = nullptr;
    QDoubleSpinBox* remoteFooterHeightBox_ = nullptr;
    QLineEdit* remoteFooterColorEdit_ = nullptr;
    QLineEdit* remoteFooterImageEdit_ = nullptr;
    // Вкладка «Пульт»: поля profile.json, общие для пульта.
    QJsonObject remote_;                        ///< описание открытой модели (readRemote); черновик правок полей
    QJsonObject baseRemote_;                    ///< тот же профиль так, как его записал файл: сверка отложенных правок
    /// Отложенные точечные правки profile.json (поля «Пульт»/«Экраны»): путь → правка.
    /// Пуст — несохранённых правок полей нет; пишется в файл при «Сохранить изменения».
    QHash<QString, PendingEdit> pending_;
    std::optional<QJsonObject> liveScreen_;     ///< открытый экран с вводимым, ещё не записанным цветом
    std::optional<QJsonObject> liveTiles_;      ///< блок tiles с вводимым, ещё не записанным цветом
    QLineEdit* nameEdit_ = nullptr;             ///< name
    QComboBox* driverBox_ = nullptr;            ///< connection.driver
    QComboBox* sampleBox_ = nullptr;            ///< модель-образец для «Создать по образцу…» (V4.1)
    QPushButton* createFromSampleButton_ = nullptr;
    QCheckBox* touchCheck_ = nullptr;           ///< capabilities.touch
    QComboBox* navModeBox_ = nullptr;           ///< display.navigation.mode: pages/scroll (п. 1.5)
    QComboBox* navAxisBox_ = nullptr;           ///< display.navigation.axis: vertical/horizontal (п. 1.5)
    QSpinBox* fontSizeBox_ = nullptr;           ///< fonts.size: один размер текста на весь пульт
    QCheckBox* fontBoldCheck_ = nullptr;        ///< fonts.weight: bold | normal
    QLabel* tilesHint_ = nullptr;               ///< на каких экранах цвет плиток не виден
    bool writing_ = false;                      ///< идёт запись profile.json (структурная; повторный editingFinished не пишет)
    QListWidget* zoneList_ = nullptr;
    QLineEdit* idEdit_ = nullptr;
    QComboBox* kindBox_ = nullptr;
    QDoubleSpinBox* xBox_ = nullptr;
    QDoubleSpinBox* yBox_ = nullptr;
    QDoubleSpinBox* wBox_ = nullptr;
    QDoubleSpinBox* hBox_ = nullptr;
    QLabel* radiusLabel_ = nullptr;
    QDoubleSpinBox* radiusBox_ = nullptr;
    QComboBox* panelRoleBox_ = nullptr;         ///< role подложки ScreenPanel
    QFormLayout* buttonForm_ = nullptr;         ///< группа «Кнопка»: id, вид, действие
    QFormLayout* geometryForm_ = nullptr;       ///< группа «Положение и размер»
    QFormLayout* contentForm_ = nullptr;        ///< группа «Содержимое ячейки»: поля содержимого
    QWidget* contentGroup_ = nullptr;           ///< группа содержимого: видна, когда видно хотя бы одно поле (UI3)
    QList<ContentField> contentFields_;
    // У плиток два уровня оформления. Свой цвет сохраняют боковые надписи.
    QList<TileStyleField> zoneTileFields_;    ///< «Зоны»: ключи ячейки `cells[]`
    QList<TileStyleField> screenTileFields_;  ///< «Экраны»: ключи `cell` экрана
    QList<TileStyleField> remoteTileFields_;  ///< «Пульт»: ключи `tiles`
    /// Строка «Подпись» группы «Плитки» (UI7): edit + «Сбросить», вне группы (у подписи нет
    /// каскада, а рендер читает `label` прямо из ячейки).
    struct LabelField {
        QLineEdit* edit = nullptr;
        QWidget* row = nullptr;
    };
    LabelField zoneLabel_;
    QWidget* cellCaptionGroup_ = nullptr;
    QWidget* actionPanel_ = nullptr;
    QComboBox* actionBox_ = nullptr;
    QComboBox* commandBox_ = nullptr;
    QComboBox* targetBox_ = nullptr;
    QComboBox* buttonBox_ = nullptr;
    QWidget* coloursGroup_ = nullptr;   ///< цвет боковой надписи
    QLabel* selectionHint_ = nullptr;
    QLabel* checkLabel_ = nullptr;
    QListWidget* checkList_ = nullptr;
    QLabel* screenCheckLabel_ = nullptr;   ///< заголовок секции «Экран» на вкладке «Проверка»
    QListWidget* screenCheckList_ = nullptr; ///< список проблем открытого экрана
    ElidedLabel* statusLabel_ = nullptr;
    ElidedLabel* noteLabel_ = nullptr;
    QPushButton* saveButton_ = nullptr;
    QAction* drawAction_ = nullptr;
    QAction* autoAction_ = nullptr;
    /// Запуск интерпретатора для авто-зон: программа и аргументы.
    struct AutoAttempt {
        QString program;
        QStringList arguments;
    };
    QList<AutoAttempt> autoAttempts_;           ///< интерпретаторы, которые ещё не пробовали
    QProcess* autoProcess_ = nullptr;           ///< идущее распознавание; nullptr — не идёт
    QAction* selectAllAction_ = nullptr;
    QAction* duplicateAction_ = nullptr;
    QAction* deleteAction_ = nullptr;
    QAction* copyAction_ = nullptr;
    QList<QAction*> alignActions_;
};

} // namespace harmony::app
