#pragma once

/**
 * @file remoteConfig.h
 * @brief Модель конфигурации пульта: устройства, команды, кнопки, активности.
 *
 * Модель — простые структуры без зависимостей от формата файлов и от GUI.
 * Поля соответствуют тому, что хранится в UserConfiguration.xml; всё,
 * что редактор пока не использует, при чтении пропускается.
 */

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace harmony::model {

/// Значения поля `RemoteConfig::sourceFormat`. Формат UserXml себя не помечает: пустое значение —
/// UserXml. Имена совпадают с именами значений ConfigFormat.
inline constexpr std::string_view kHubSourceFormat = "Hub";
inline constexpr std::string_view kBinaryHidSourceFormat = "BinaryHid";

/**
 * @brief Как команда доставляется устройству.
 *
 * У Harmony 900 всё инфракрасное; хаб умеет и остальное.
 */
enum class Transport {
    Ir,            ///< Инфракрасный сигнал
    Bluetooth,     ///< Клавиатура или пульт Bluetooth HID
    Network,       ///< Устройство по сети (например, Android TV)
    HomeAssistant, ///< Устройство Home Assistant
    Unknown,       ///< Канал не указан в исходной конфигурации
};

/**
 * @brief Ссылка команды Device Sequence на запись SsIr.bin.
 *
 * Номер устройства — позиция таблицы в файле, номер последовательности — позиция
 * внутри неё. Оба числа пишет Logitech; редактор их читает и проверяет.
 */
struct SequenceRef {
    int device = 0;   ///< Номер таблицы устройства в SsIr.bin
    int sequence = 0; ///< Номер последовательности в таблице

    [[nodiscard]] bool operator==(const SequenceRef&) const = default;
};

/// Свойство «имя = значение» из раздела <Properties>.
using Property = std::pair<std::string, std::string>;

/**
 * @brief Один шаг действия: кому и что отправляется, как записано в файле.
 *
 * Форма сверена с двумя настоящими файлами (900 и 1100): <Action> содержит <Target>,
 * <Operation><Name> и список <Parameter name="…"> в порядке файла.
 */
struct ActionStep {
    std::string target;                 ///< <Target> — Device
    std::string operation;              ///< <Operation><Name> — SendCommand или SetValue
    std::vector<Property> parameters;   ///< <Parameter name="…"> в порядке файла

    [[nodiscard]] bool operator==(const ActionStep&) const = default;
};

/**
 * @brief Элемент группы действий состояния: значение и шаги, которые к нему приводят.
 *
 * kind — имя элемента из файла (SetAction, ChangeAction, NextAction); для <StartAction>
 * Action лежит прямо в группе, тогда kind пустой. value — <Name> внутри элемента;
 * у NextAction его нет.
 */
struct StateAction {
    std::string kind;                   ///< SetAction, ChangeAction, NextAction; пусто — Action
    std::string value;                  ///< <Name> — значение; пусто — имени нет
    std::vector<ActionStep> steps;      ///< <Action> в порядке файла

    [[nodiscard]] bool operator==(const StateAction&) const = default;
};

/// Группа действий состояния: DiscreteActions, RelativeActions или StartAction.
struct StateActionGroup {
    std::string name;                   ///< имя группы, как она записана в файле
    std::vector<StateAction> actions;   ///< элементы группы в порядке файла

    [[nodiscard]] bool operator==(const StateActionGroup&) const = default;
};

/**
 * @brief Состояние устройства, которое пульт отслеживает («Power», «Input»).
 *
 * Модель хранит имя, возможные значения, задержку и действия переходов так, как они
 * записаны в файле.
 */
struct DeviceState {
    std::string id;                       ///< Id состояния из <State>
    std::vector<std::string> values;      ///< Возможные значения в порядке файла
    std::optional<int> delayMs;           ///< <Delay>; пусто — элемента в файле нет
    std::vector<StateActionGroup> groups; ///< Группы действий в порядке файла

    [[nodiscard]] bool operator==(const DeviceState&) const = default;
};

/// Одна цифра цифровой клавиатуры: значение и шаг, который она отправляет.
struct NumericKey {
    int value = 0;      ///< <Digit value="N">
    ActionStep step;    ///< <Action> цифры

    [[nodiscard]] bool operator==(const NumericKey&) const = default;
};

/**
 * @brief Цифровая клавиатура устройства (<Numeric>).
 *
 * sections — имена блоков файла: у 900 это FirstDigit, у 1100 FirstDigit, MiddleDigit
 * и LastDigit. Цифры остаются в порядке файла.
 */
struct NumericKeyboard {
    int fixedDigits = 0;                        ///< <FixedDigits>
    std::vector<std::string> sections;          ///< имена блоков в порядке файла
    std::vector<std::pair<std::string, NumericKey>> keys; ///< блок → цифра, в порядке файла

    [[nodiscard]] bool operator==(const NumericKeyboard&) const = default;
};

/**
 * @brief Команда устройства («PowerToggle», «VolumeUp» и т.п.).
 *
 * Поля @c protocol и @c code — представление Harmony 900: номер записи в
 * `IrProto.bin` и ссылка в `SsIr.bin`. У Device Sequence (1100) их нет: команда
 * ссылается на записанные последовательности @c press и @c hold в `SsIr.bin`.
 * У остальных форматов команду описывают @c protocolName и @c native.
 */
struct Command {
    std::string name; ///< Имя команды; по нему на команду ссылаются кнопки и активности
    Transport transport = Transport::Ir; ///< Канал доставки
    int protocol = 0; ///< Harmony 900: номер ИК-протокола (описание — в IrProto.bin)
    std::string code; ///< Harmony 900: код команды в шестнадцатеричном виде, как в файле («0x...»)
    std::string protocolName; ///< Имя протокола текстом («Toshiba 32 Bit»); пусто — формат задаёт протокол иначе
    std::string native;       ///< Исходная запись кода в терминах формата; пусто — нет
    /// Код подобран из базы ИК-кодов по модели и именам команд, а не прочитан с хаба;
    /// настоящий код на хабе может отличаться.
    bool fromDatabase = false;
    int controllerId = 0;             ///< <ControllerId> команды: контроллер, который её исполняет
    std::optional<SequenceRef> press; ///< Device Sequence: последовательность короткого нажатия
    std::optional<SequenceRef> hold;  ///< Device Sequence: последовательность удержания
    /// Модели пультов, для которых команда выключена владельцем: в пакет для этой
    /// модели она не кладётся (вместе со ссылками на неё), в пакет для других —
    /// кладётся. Одна конфигурация на два пульта: выключение не должно ломать другой.
    std::vector<std::string> disabledFor;

    [[nodiscard]] bool operator==(const Command&) const = default;
};

/**
 * @brief Кнопка на экране пульта или привязка аппаратной клавиши.
 */
struct Button {
    std::string name;     ///< Аппаратная кнопка пульта («VolumeUp», «Menu»); пусто — экранная
    std::string label;    ///< Подпись; может быть пустой, если задан значок
    std::string icon;     ///< Имя значка (например, «teletext_off»), может быть пустым
    int position = 0;     ///< Позиция кнопки внутри группы
    std::string actionId; ///< Действие: «<id устройства>_<команда>_<модификатор>»

    [[nodiscard]] bool operator==(const Button&) const = default;
};

/**
 * @brief Группа кнопок (страница или раздел экрана пульта).
 */
struct ControlGroup {
    std::string name;            ///< Имя группы из файла (например, «Misc»)
    std::vector<Button> buttons; ///< Кнопки группы в порядке файла

    [[nodiscard]] bool operator==(const ControlGroup&) const = default;
};

/**
 * @brief Устройство, которым управляет пульт (ТВ, ресивер, медиаплеер).
 */
struct Device {
    std::string id;           ///< Уникальный идентификатор внутри конфигурации
    std::string type;         ///< Тип устройства («Television», «Receiver», ...)
    std::string manufacturer; ///< Производитель
    std::string model;        ///< Модель
    std::string label;        ///< Имя, которое видит пользователь на пульте
    std::vector<ControlGroup> controlGroups; ///< Кнопки устройства на экране пульта
    std::vector<Command> commands;           ///< ИК-команды устройства
    std::vector<std::string> inputs; ///< Входы, которые пульт умеет переключать («HDMI1», ...)
    std::vector<DeviceState> states; ///< Состояния устройства в порядке файла (<States>)
    std::vector<Property> properties; ///< Свойства устройства (<Properties>)
    /// Паузы команд устройства (<Commands><Properties>): PressPreSilence, PressInterKey,
    /// HoldPreSilence, HoldInterKey. Свойства блока команд, а не устройства.
    std::vector<Property> timing;
    std::optional<int> controllerId;  ///< <ControllerId> устройства; пусто — элемента в файле нет
    std::optional<NumericKeyboard> numeric; ///< Цифровая клавиатура (<Numeric>); пусто — блока нет
    bool powerControlled = false;    ///< Пульт знает, включено ли оно (есть состояние Power)
    bool notSent = false;            ///< «Не отправлять на пульт» (см. kNotSentMarker)
    bool hasChannelList = false;     ///< В <Presentation> был пустой <ChannelList/> — факт элемента

    [[nodiscard]] bool operator==(const Device&) const = default;

    /**
     * @brief Ищет команду по имени.
     * @param commandName Имя команды.
     * @return Указатель на команду или nullptr, если такой нет.
     */
    [[nodiscard]] const Command* findCommand(const std::string& commandName) const;

    /**
     * @brief Имя для показа пользователю.
     * @return Подпись устройства, а если она пустая — «производитель модель».
     */
    [[nodiscard]] std::string displayName() const;
};

/**
 * @brief Пометка «не отправлять на пульт»: XML-комментарий первым в <Device> или <Activity>.
 *
 * Комментарий любой разборщик XML пропускает, так что пометка безвредна, даже
 * если файл попадёт на пульт другим путём; при записи из программы помеченное
 * в конфигурацию для пульта не входит вовсе.
 */
inline constexpr const char* kNotSentMarker = "harmony:not-sent";

/**
 * @brief Роль устройства в активности: какое устройство отвечает за звук, картинку и т.д.
 */
struct ActivityRole {
    std::string name;     ///< Имя роли («DEFAULT», «VOLUME», «DISPLAY», ...)
    std::string deviceId; ///< Устройство, выполняющее роль
    bool presentation = false; ///< В файле был <Presentation/> (пустой) — факт элемента

    [[nodiscard]] bool operator==(const ActivityRole&) const = default;
};

/**
 * @brief Активность («Смотреть ТВ», «Слушать музыку»).
 */
struct Activity {
    std::string id;                          ///< Уникальный идентификатор («-1» — «Выключить всё»)
    std::string type;                        ///< Тип активности («VirtualTelevisionN», «PowerOff», ...)
    std::string label;                       ///< Имя, которое видит пользователь
    std::vector<ActivityRole> roles;         ///< Роли устройств
    std::vector<std::string> powerOn;        ///< Устройства, которые включаются
    std::vector<std::string> powerOff;       ///< Устройства, которые выключаются
    std::vector<ControlGroup> controlGroups; ///< Кнопки активности на экране пульта
    /// Входы, которые активность переключает при запуске: устройство → вход.
    std::vector<std::pair<std::string, std::string>> inputs;
    std::vector<ActionStep> steps;      ///< Шаги запуска (<EnterActions><Action>) в порядке файла
    std::vector<Property> properties; ///< Свойства активности (<Properties>)
    bool notSent = false; ///< «Не отправлять на пульт» (см. kNotSentMarker)
    bool hasChannelList = false; ///< В <Presentation> был пустой <ChannelList/> — факт элемента

    [[nodiscard]] bool operator==(const Activity&) const = default;

    /**
     * @brief Устройство роли.
     * @param roleName Имя роли («DEFAULT», «VOLUME», «DISPLAY»).
     * @return Id устройства; пусто — роли нет.
     */
    [[nodiscard]] std::string roleDevice(const std::string& roleName) const;

    /// @return true для служебной активности «Выключить всё».
    [[nodiscard]] bool isPowerOff() const { return type == "PowerOff"; }

    /**
     * @brief Участвует ли устройство в активности (включается или выполняет роль).
     * @param deviceId Идентификатор устройства.
     * @return true, если устройство есть в powerOn или в ролях.
     */
    [[nodiscard]] bool usesDevice(const std::string& deviceId) const;
};

/**
 * @brief Пользователь файла (<User>): идентификатор, настройки и имя.
 *
 * В настоящем файле 900 блок есть всегда; если его нет, все поля пусты и писатель блок
 * не создаёт. Пустой <User/> (без Id) модель от «блока не было» не отличает — такого
 * файла среди измеренных нет.
 */
struct DocumentUser {
    std::string id;                    ///< <User><Id>
    std::vector<Property> properties;  ///< <User><Properties> (TrainingWheels, LocaleId, …)
    std::string firstName;             ///< <User><Presentation><FirstName>
    std::string lastName;              ///< <User><Presentation><LastName>
    bool presentation = false;         ///< В файле был <Presentation> — даже с пустыми именами

    [[nodiscard]] bool operator==(const DocumentUser&) const = default;
};

/**
 * @brief Контроллер файла (<Controller>): устройство, исполняющее команды.
 *
 * На него ссылаются Device::controllerId и Command::controllerId. У 900 один контроллер
 * «Protocol Code»; список нужен, чтобы ссылки не указывали на неописанный контроллер.
 */
struct DocumentController {
    std::string id;                    ///< <Controller><Id>
    std::string type;                  ///< <Controller><Type> («Protocol Code»)
    std::string manufacturer;          ///< <Controller><Manufacturer>
    std::string model;                 ///< <Controller><Model>
    std::vector<Property> properties;  ///< <Controller><Properties>
    std::string label;                 ///< <Controller><Presentation><Label>

    [[nodiscard]] bool operator==(const DocumentController&) const = default;
};

/**
 * @brief Полная конфигурация пульта.
 */
struct RemoteConfig {
    std::vector<Property> properties; ///< Служебные свойства файла (версия, хеш, дата)
    DocumentUser user;                ///< Пользователь (<User>)
    std::vector<DocumentController> controllers; ///< Контроллеры (<Controller>) в порядке файла
    /// Хеш таблицы протоколов (<Protocols><Hash>). В файле он есть и свойством
    /// ProtocolCacheHash; модель хранит значение один раз, писатель восстанавливает оба места.
    std::optional<std::string> protocolsHash;
    /// Формат, из которого документ открыт: «Hub», «BinaryHid»; пусто — UserXml.
    /// Это решение читателя (I1), а не данные файла: свойство SourceFormat в модели не дублируется.
    std::string sourceFormat;
    std::vector<Device> devices;      ///< Все устройства в порядке файла
    std::vector<Activity> activities; ///< Все активности в порядке файла

    /**
     * @brief Значение свойства файла.
     * @param name Имя свойства (например, «LastUpdated»).
     * @return Значение или пустая строка, если свойства нет.
     */
    [[nodiscard]] std::string property(const std::string& name) const;

    /**
     * @brief Ищет устройство по идентификатору.
     * @param deviceId Идентификатор устройства.
     * @return Указатель на устройство или nullptr. Указатель действителен,
     *         пока не изменяется вектор devices.
     */
    [[nodiscard]] Device* findDevice(const std::string& deviceId);

    /// @copydoc findDevice(const std::string&)
    [[nodiscard]] const Device* findDevice(const std::string& deviceId) const;

    /**
     * @brief Ищет активность по идентификатору.
     * @param activityId Идентификатор активности.
     * @return Указатель на активность или nullptr.
     */
    [[nodiscard]] const Activity* findActivity(const std::string& activityId) const;

    /**
     * @brief Проверяет, используется ли устройство хотя бы в одной активности.
     * @param deviceId Идентификатор устройства.
     * @return true, если устройство включается или выполняет роль в какой-либо активности.
     */
    [[nodiscard]] bool isDeviceUsed(const std::string& deviceId) const;

    /// @return Общее число ИК-команд всех устройств.
    [[nodiscard]] std::size_t commandCount() const;

    /// @return Число активностей без служебной «кнопки Off» (PowerOff).
    [[nodiscard]] std::size_t userActivityCount() const;

    /**
     * @brief Не уйдёт ли активность на пульт: помечена сама или ей нужно (включение,
     *        роль, кнопки) устройство с пометкой «не отправлять на пульт».
     */
    [[nodiscard]] bool isActivityNotSent(const Activity& activity) const;

    /**
     * @brief Нужно ли активности устройство: включает его, даёт ему роль или шлёт ему команды кнопками.
     * @param activity Активность.
     * @param deviceId Идентификатор устройства.
     */
    [[nodiscard]] static bool activityNeedsDevice(const Activity& activity, const std::string& deviceId);

    /**
     * @brief Устройства с пометкой «не отправлять на пульт», из-за которых не уйдёт активность.
     * @param activity Активность.
     * @return Устройства в порядке файла; пусто — устройства активность не держат.
     */
    [[nodiscard]] std::vector<const Device*> notSentDevicesOf(const Activity& activity) const;

    /// Модель сравнивается целиком — это нужно тесту круга (P1): файл → модель → файл → модель.
    [[nodiscard]] bool operator==(const RemoteConfig&) const = default;
};

} // namespace harmony::model
