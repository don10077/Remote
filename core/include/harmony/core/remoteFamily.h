#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "harmony/core/formats/container.h"

namespace harmony {

/**
 * @brief Геометрия экрана семейства: размеры LCD и границы, по которым читается текст подписей.
 *
 * Нули — экрана нет или он неизвестен. Для 900 и 1000 одна архитектура, но разные
 * размеры, поэтому геометрия модели решается отдельно, не на уровне семейства.
 */
struct ScreenGeometry {
    int width = 0;             ///< пиксели LCD; 0 — экрана нет или он неизвестен
    int height = 0;            ///< пиксели LCD; 0 — экрана нет или он неизвестен
    int headerBottom = 0;      ///< y ниже заголовка
    int footerTop = 0;         ///< y начала нижней строки подсказки
    int softQuarterX = 0;      ///< левая/правая граница группировки подписей
    int softQuarterY = 0;      ///< верхняя/нижняя граница группировки подписей
    bool monochrome = false;   ///< монохромный экран
};

/**
 * @brief Форма ответа на чтение файла по файловому протоколу.
 *
 * Два файла на одном пульте — две формы: `/sys/sysinfo` отвечает строками «имя значение»,
 * `/rf/deviceinfo` — ответом на запрос в виде JSON. Форму нельзя переносить с файла на файл.
 * `Unknown` означает, что форма файла не подтверждена: читатель её не предполагает.
 */
enum class FileShape { TextLines, JsonObject, BinaryContainer, Unknown };

/**
 * @brief Файл, который семейство подтверждает по файловому протоколу.
 *
 * `confirmedOn` — модели каталога, на которых ответ подтверждён readings. Пустой список —
 * подтверждения нет. Строка ничего не обещает моделям, которых в списке нет: путь не считается
 * существующим, пока пульт на него не ответил.
 */
struct AnswerableFile {
    std::string_view path;                         ///< путь, который пульт открывает
    FileShape shape;                               ///< чем именно он отвечает
    std::span<const std::string_view> confirmedOn; ///< модели, где ответ подтверждён
};

/**
 * @brief Соответствие логического номера секции фактическому слоту контейнера.
 *
 * Пустая таблица означает прямое соответствие номера и слота. Если таблица заполнена,
 * ненайденный номер не читается, как это делала ветка arch 10.
 */
struct SectionSlot {
    unsigned base = 0;
    unsigned raw = 0;
};

/**
 * @brief Как семейство хранит ИК-данные команд.
 *
 * У 900 и остальных моделей это <Protocol> + <Code> и таблица IrProto.bin;
 * у 1100 (Device Sequence) — ссылки <Press>/<Hold> на записанные последовательности
 * SsIr.bin. Разница — свойство семейства, а не проверка id модели.
 */
enum class IrStorage {
    ProtocolCode,   ///< <Protocol> и <Code>, тайминги в IrProto.bin
    DeviceSequence, ///< <Press>/<Hold> — номера последовательностей SsIr.bin
};

/**
 * @brief Где семейство хранит определения действий кнопок.
 *
 * У 900 — отдельный файл ActionLists.xml: в снятой копии 507 определений, а в
 * UserConfiguration.xml только ссылки кнопок. У 1100 определения лежат внутри
 * UserConfiguration.xml, отдельного файла в снятой копии нет. Это свойство семейства,
 * а не проверка id модели.
 */
enum class ActionStorage {
    SeparateFile,                ///< ActionLists.xml
    EmbeddedInUserConfiguration, ///< <ActionList> внутри UserConfiguration.xml
};

/**
 * @brief Что семейство показывает в клетке экрана кнопки.
 *
 * 1100 (arch 11) — текст: в настоящем config 1100 у всех 195 кнопок с позицией текст,
 * значков в клетках нет. 900 (arch 15) — значок. Архитектуры без замеренного файла ничего
 * не утверждают — там `Unknown`, и проверка молчит.
 */
enum class CellLabelStyle { TextInCell, IconInCell, Unknown };

/**
 * @brief Как семейство включает страницы активности свойствами.
 *
 * 900 (arch 15) — два общих флага: `ControlGroup_Soft Buttons` и
 * `ControlGroup_Hard Buttons`. 1100 (arch 11) — по флагу на страницу:
 * `ControlGroup_<имя страницы>`, по одному на каждую страницу активности. Значение
 * взято из реальных файлов (замер 30.11); архитектур, где файла нет, оно ни о чём не
 * говорит — там `Unknown`, и перенос свойства не меняет.
 */
enum class PagePropertyStyle { GenericFlags, PerGroupFlags, Unknown };

/**
 * @brief Описание семейства архитектуры.
 *
 * S1 содержит ключ, название, рамку контейнера и экран. S2 добавляет поля по каждой
 * реальной ветке разбора: текст, глифы, программа рисования, секции и сдвиг страниц.
 */
struct RemoteFamily {
    int architecture = 0;                            ///< ключ
    std::string_view title;                          ///< название семейства
    std::optional<formats::ContainerFamily> container; ///< рамка контейнера, если есть

    // --- S2: особенности разбора образа, по одной на каждую реальную ветку кода ---
    bool wideTextCodes = true;                       ///< код символа >127 продолжается вторым байтом
    bool monoGlyphs = false;                         ///< монохромные глифы
    bool nestedDrawingFollows0x16 = true;            ///< код 0x16 читает вложенную программу рисования
    unsigned commandIndexShift = 0;                  ///< сдвиг номера команды
    int sectionFirstSplit = -1;                      ///< после этого логического номера слот сдвигается
    int sectionSecondSplit = -1;                     ///< второй сдвиг слотов
    std::span<const SectionSlot> sectionSlots;       ///< точные слоты, если прямой номер не подходит

    ScreenGeometry screen;

    /// Файлы, которые семейство подтверждает по файловому протоколу (I9). Пустой список —
    /// подтверждений нет, и читатель ничего не отправляет.
    std::span<const AnswerableFile> answerableFiles;

    /// Имена значков экранных кнопок, которые знает семейство (U6). Пустой список — имён нет:
    /// семейство ничего не утверждает, и проверка не пишет предупреждение про значок.
    std::span<const std::string_view> buttonIcons;

    /// Способ хранения ИК-данных команд (D1). По умолчанию — протокол и записанный код 900.
    IrStorage irStorage = IrStorage::ProtocolCode;

    /// Где семейство хранит определения действий кнопок (D2.2). По умолчанию — отдельный файл.
    ActionStorage actionStorage = ActionStorage::SeparateFile;

    /// Как семейство включает страницы активности (замер 30.11). По умолчанию — неизвестно,
    /// и перенос свойства не меняет.
    PagePropertyStyle pageProperties = PagePropertyStyle::Unknown;

    /// Что семейство показывает в клетке экрана (замер 30.11). По умолчанию — неизвестно,
    /// и проверка об этом не сообщает.
    CellLabelStyle cellLabel = CellLabelStyle::Unknown;

    /// Есть ли у семейства писатель формата UserXml (X5, P7). По умолчанию — нет: семейства,
    /// где формат не подтверждён настоящими файлами, не участвуют в сборке пакета.
    bool userXmlWriter = false;

    /// @return фактический слот секции по логическому номеру; nullopt — секции нет.
    [[nodiscard]] std::optional<unsigned> sectionSlot(unsigned base) const {
        if (!sectionSlots.empty()) {
            for (const auto& slot : sectionSlots) {
                if (slot.base == base) {
                    return slot.raw;
                }
            }
            return std::nullopt;
        }
        unsigned raw = base;
        if (sectionFirstSplit >= 0 && base >= static_cast<unsigned>(sectionFirstSplit)) {
            ++raw;
        }
        if (sectionSecondSplit >= 0 && base >= static_cast<unsigned>(sectionSecondSplit)) {
            ++raw;
        }
        return raw;
    }
};

/// @return описание семейства по архитектуре; nullptr — семейство не описано.
[[nodiscard]] const RemoteFamily* remoteFamily(int architecture);
/// @return способ хранения ИК-данных семейства; неизвестная архитектура — ProtocolCode.
[[nodiscard]] IrStorage irStorageOf(int architecture);
/// @return где семейство хранит определения действий; неизвестная архитектура — SeparateFile.
[[nodiscard]] ActionStorage actionStorageOf(int architecture);
/// @return как семейство включает страницы активности; неизвестная архитектура — Unknown.
[[nodiscard]] PagePropertyStyle pagePropertyStyleOf(int architecture);
/// @return что семейство показывает в клетке экрана; неизвестная архитектура — Unknown.
[[nodiscard]] CellLabelStyle cellLabelStyleOf(int architecture);
/// @return есть ли у семейства писатель формата UserXml; неизвестная архитектура — false.
[[nodiscard]] bool hasUserXmlWriter(int architecture);
/// @return строка файла по пути для архитектуры; nullptr — такой строки в семействе нет.
[[nodiscard]] const AnswerableFile* answerableFile(int architecture, std::string_view path);
/// @return true, если ответ на этот путь подтверждён именно на этой модели семейства.
[[nodiscard]] bool confirmedOn(const AnswerableFile& entry, std::string_view modelId);

} // namespace harmony
