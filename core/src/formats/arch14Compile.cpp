/** @file arch14Compile.cpp
 * @brief Компилятор полного образа arch 14: пересборка из IR плюс явный перенос.
 * Формат: harmony-explorations/reference/config-format (MIT), локальная копия —
 * container.md (таблица слотов и массивы указателей), state.md (number sender,
 * слот 16). Измеренные паттерны (заголовок слота 4, таблицы слотов 7, 12, 14,
 * 15, 16) проверены зондами temp/probeCompileInputs.py и temp/probeCarryRefs.py
 * на дампах 665, 650 и 600; запись number sender — temp/probeNumSender.py.
 */
#include "harmony/core/formats/arch14Compile.h"

#include "harmony/core/formats/container.h"

#include <algorithm>
#include <array>
#include <limits>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace harmony::formats {
namespace {

constexpr std::size_t kHeaderSize = 0x5f;
constexpr std::size_t kWindow = 0x10000;
constexpr std::size_t kAddressLimit = 0x1000000;
constexpr std::size_t kStatusScreens = 30;   ///< служебных экранов в заголовке слота 4
constexpr std::size_t kSlot4Header = 125;    ///< измеренный заголовок секции 4

/// Непрозрачные слоты: копируются байт-в-байт, их таблицы ссылаются в префикс.
constexpr std::array<std::size_t, 4> kOpaqueSlots{0, 1, 2, 3};

/// Секции, которые компилятор пересобирает из промежуточного представления.
constexpr std::array<std::size_t, 9> kRebuiltSlots{4, 5, 6, 8, 9, 10, 11, 13, 17};

/// Шестнадцатеричное u24 для сообщений об ошибках (std::format в ядре не используется).
std::string hex24(std::uint32_t value) {
    static constexpr char digits[] = "0123456789abcdef";
    std::string out = "0x";
    for (int shift = 20; shift >= 0; shift -= 4)
        out += digits[(value >> shift) & 0xF];
    return out;
}

/// Чтение u24 little endian с проверкой границ.
Result<std::uint32_t> readU24(std::span<const std::uint8_t> data, std::size_t at) {
    if (at + 3 > data.size())
        return makeError(ErrorCode::Format, "arch14 compile: pointer read past the end of the image");
    return static_cast<std::uint32_t>(data[at]) |
           (static_cast<std::uint32_t>(data[at + 1]) << 8) |
           (static_cast<std::uint32_t>(data[at + 2]) << 16);
}

/// Блок переносимых данных: имя, байты из старого образа, fixup'ы, без окна.
Arch14Block carryBlock(std::string name, std::span<const std::uint8_t> payload, std::size_t begin,
                       std::size_t end, std::vector<Arch14Fixup> fixups = {}) {
    Arch14Block block;
    block.name = std::move(name);
    block.bytes.assign(payload.begin() + static_cast<std::ptrdiff_t>(begin),
                       payload.begin() + static_cast<std::ptrdiff_t>(end));
    block.fixups = std::move(fixups);
    block.keepInWindow = false;
    return block;
}

/// Индекс блока с точным именем; size() — если блока нет.
std::size_t findBlock(const std::vector<Arch14Block>& blocks, std::string_view name) {
    for (std::size_t i = 0; i < blocks.size(); ++i)
        if (blocks[i].name == name) return i;
    return blocks.size();
}

} // namespace

Result<Arch14CompileResult> compileArch14Image(std::span<const std::uint8_t> payload) {
    auto frame = parseContainer(payload);
    if (!frame) return std::unexpected(frame.error());
    if (frame->family->architecture != 14 || frame->base != kArch14Base)
        return makeError(ErrorCode::Format, "arch14 compile: expected an arch 14 image at base 0x030000");
    for (std::size_t s = 18; s < frame->sections.size(); ++s)
        if (frame->sections[s])
            return makeError(ErrorCode::Format, "arch14 compile: unexpected populated slot %1", {std::to_string(s)});

    std::array<std::optional<ContainerRange>, 18> ranges{};
    for (std::size_t s = 0; s < ranges.size(); ++s)
        ranges[s] = containerSectionRange(*frame, s);
    for (const std::size_t s : kRebuiltSlots)
        if (!ranges[s])
            return makeError(ErrorCode::Format, "arch14 compile: section %1 is required to rebuild",
                             {std::to_string(s)});

    // Заголовок слота 4: измеренный паттерн (arch14Build.cpp); при расхождении
    // пересобранная секция была бы другой, поэтому отказ, а не тихая подмена.
    const std::size_t slot4 = ranges[4]->begin;
    if (ranges[4]->end - slot4 < kSlot4Header)
        return makeError(ErrorCode::Format, "arch14 compile: section 4 is shorter than its 125-byte header");
    auto firstStatusScreen = readU24(payload, slot4);
    if (!firstStatusScreen) return std::unexpected(firstStatusScreen.error());
    auto magic = readU24(payload, slot4 + 3);
    if (!magic) return std::unexpected(magic.error());
    if (*magic != kStatusScreens)
        return makeError(ErrorCode::Format, "arch14 compile: section 4 header magic is %1, expected 30",
                         {std::to_string(*magic)});
    for (std::size_t i = 0; i < kStatusScreens; ++i) {
        auto entry = readU24(payload, slot4 + 6 + 4 * i);
        if (!entry) return std::unexpected(entry.error());
        if (*entry != *firstStatusScreen + i)
            return makeError(ErrorCode::Format,
                             "arch14 compile: section 4 header entry %1 does not follow firstStatusScreen",
                             {std::to_string(i)});
        if (i + 1 < kStatusScreens && payload[slot4 + 9 + 4 * i] != static_cast<std::uint8_t>(i + 1))
            return makeError(ErrorCode::Format, "arch14 compile: section 4 header mark %1 is out of order",
                             {std::to_string(i)});
    }

    // Промежуточное представление и блоки билдеров.
    auto commands = readArch14Commands(payload);
    if (!commands) return std::unexpected(commands.error());
    auto runtime = readArch14Runtime(payload);
    if (!runtime) return std::unexpected(runtime.error());
    auto screens = readArch14Screens(payload);
    if (!screens) return std::unexpected(screens.error());
    auto irBlocks = buildArch14Commands("ir", *commands, *firstStatusScreen);
    if (!irBlocks) return std::unexpected(irBlocks.error());
    auto runtimeBlocks = buildArch14Runtime("runtime", *runtime);
    if (!runtimeBlocks) return std::unexpected(runtimeBlocks.error());
    auto screenBlocks = buildArch14Screens("screens", *screens);
    if (!screenBlocks) return std::unexpected(screenBlocks.error());

    // Блоки экранов раскладываются по секциям: режимы (6), списки (8),
    // программы (11), изображения (17); между ними лягут другие секции.
    const auto idxLists = findBlock(*screenBlocks, "screens:lists");
    const auto idxPrograms = findBlock(*screenBlocks, "screens:programs");
    const auto idxPictures = findBlock(*screenBlocks, "screens:pictures");
    if (idxLists >= idxPrograms || idxPrograms >= idxPictures || idxPictures == screenBlocks->size())
        return makeError(ErrorCode::Format, "arch14 compile: screen builder returned unexpected blocks");
    std::vector<Arch14Block> modesGroup{screenBlocks->begin(), screenBlocks->begin() + idxLists};
    const Arch14Block& listsBlock = screenBlocks->at(idxLists);
    std::vector<Arch14Block> programsGroup{screenBlocks->begin() + idxPrograms,
                                           screenBlocks->begin() + idxPictures};
    const Arch14Block& picturesBlock = screenBlocks->at(idxPictures);

    // Блоки времени выполнения: контексты (9) и объекты (10) — до программ,
    // состояния (13) — после слота 12; порядок вектора билдера это уже даёт.
    const auto idxStates = findBlock(*runtimeBlocks, "runtime:states");
    if (idxStates == 0 || idxStates == runtimeBlocks->size())
        return makeError(ErrorCode::Format, "arch14 compile: runtime builder returned unexpected blocks");
    std::vector<Arch14Block> contextObjectBlocks{runtimeBlocks->begin(), runtimeBlocks->begin() + idxStates};
    std::vector<Arch14Block> stateBlocks{runtimeBlocks->begin() + idxStates, runtimeBlocks->end()};

    // Префикс: от 0x5f до начала первой секции; переносится на тот же адрес.
    std::size_t prefixEnd = std::numeric_limits<std::size_t>::max();
    for (const auto& range : ranges)
        if (range) prefixEnd = std::min(prefixEnd, range->begin);
    const auto inPrefix = [&](std::uint32_t absolute) {
        return absolute >= kArch14Base + kHeaderSize && absolute < kArch14Base + prefixEnd;
    };

    Arch14CompileReport report;
    report.oldEndAddress = frame->endAddress;

    // Слот 7 (наборы шрифтов): u16 count и u24-цели внутри старой области слота 6.
    std::optional<Arch14Block> slot7Block;
    std::size_t slot7Count = 0;
    if (ranges[7]) {
        const auto range = *ranges[7];
        if (range.end - range.begin < 2)
            return makeError(ErrorCode::Format, "arch14 compile: slot 7 is shorter than its count");
        slot7Count = static_cast<std::size_t>(payload[range.begin]) |
                     (static_cast<std::size_t>(payload[range.begin + 1]) << 8);
        if (2 + 3 * slot7Count > range.end - range.begin)
            return makeError(ErrorCode::Format, "arch14 compile: slot 7 table crosses its section");
        std::vector<Arch14Fixup> fixups;
        for (std::size_t i = 0; i < slot7Count; ++i) {
            auto target = readU24(payload, range.begin + 2 + 3 * i);
            if (!target) return std::unexpected(target.error());
            if (*target < kArch14Base || *target - kArch14Base >= payload.size() - 6)
                return makeError(ErrorCode::Format, "arch14 compile: slot 7 target %1 lies outside the image",
                                 {hex24(*target)});
            const std::size_t pos = *target - kArch14Base;
            if (pos < ranges[6]->begin || pos >= ranges[6]->end)
                return makeError(ErrorCode::Format,
                                 "arch14 compile: slot 7 target %1 lies outside the carried slot 6 region",
                                 {hex24(*target)});
            fixups.push_back({2 + 3 * i, {"carry:slot6", pos - ranges[6]->begin}});
        }
        slot7Block = carryBlock("carry:slot:7", payload, range.begin, range.end, std::move(fixups));
        report.remappedSlot7 = slot7Count;
    }

    // Слот 15 (группы параметров): u8 count и u24-цели внутри слота 14.
    std::optional<Arch14Block> slot15Block;
    std::size_t slot15Count = 0;
    if (ranges[15]) {
        if (!ranges[14])
            return makeError(ErrorCode::Format, "arch14 compile: slot 15 points into slot 14, which is absent");
        const auto range = *ranges[15];
        if (range.end - range.begin < 1)
            return makeError(ErrorCode::Format, "arch14 compile: slot 15 has no count byte");
        slot15Count = payload[range.begin];
        if (1 + 3 * slot15Count > range.end - range.begin)
            return makeError(ErrorCode::Format, "arch14 compile: slot 15 table crosses its section");
        std::vector<Arch14Fixup> fixups;
        for (std::size_t i = 0; i < slot15Count; ++i) {
            auto target = readU24(payload, range.begin + 1 + 3 * i);
            if (!target) return std::unexpected(target.error());
            if (*target < kArch14Base || *target - kArch14Base >= payload.size() - 6)
                return makeError(ErrorCode::Format, "arch14 compile: slot 15 target %1 lies outside the image",
                                 {hex24(*target)});
            const std::size_t pos = *target - kArch14Base;
            if (pos < ranges[14]->begin || pos >= ranges[14]->end)
                return makeError(ErrorCode::Format, "arch14 compile: slot 15 target %1 lies outside slot 14",
                                 {hex24(*target)});
            fixups.push_back({1 + 3 * i, {"carry:slot:14", pos - ranges[14]->begin}});
        }
        slot15Block = carryBlock("carry:slot:15", payload, range.begin, range.end, std::move(fixups));
        report.remappedSlot15 = slot15Count;
    }

    // Слоты 12, 14 (таблица указателей) и 16 (number sender): u8 count и u24-цели.
    // Все цели обязаны лежать в префиксе — он переносится на тот же адрес, и
    // такие ссылки переживают перенос; прочее в этих слотах — непрозрачный хвост.
    for (const std::size_t s : {12, 14, 16}) {
        if (!ranges[s]) continue;
        const auto range = *ranges[s];
        if (range.end - range.begin < 1)
            return makeError(ErrorCode::Format, "arch14 compile: slot %1 has no count byte", {std::to_string(s)});
        const std::size_t count = payload[range.begin];
        if (1 + 3 * count > range.end - range.begin)
            return makeError(ErrorCode::Format, "arch14 compile: slot %1 table crosses its section",
                             {std::to_string(s)});
        for (std::size_t i = 0; i < count; ++i) {
            auto target = readU24(payload, range.begin + 1 + 3 * i);
            if (!target) return std::unexpected(target.error());
            if (!inPrefix(*target))
                return makeError(ErrorCode::Format,
                                 "arch14 compile: slot %1 target %2 lies outside the prefix and cannot be carried",
                                 {std::to_string(s), hex24(*target)});
        }
    }

    // Сборка: порядок блоков задаёт порядок адресов секций (строгое возрастание).
    Arch14Layout layout;
    layout.capacity = kAddressLimit - kArch14Base;
    layout.prefix.assign(payload.begin() + static_cast<std::ptrdiff_t>(kHeaderSize),
                         payload.begin() + static_cast<std::ptrdiff_t>(prefixEnd));
    std::vector<Arch14Block>& blocks = layout.blocks;
    struct CarriedInfo {
        std::string name;
        std::size_t oldBegin = 0;
        std::size_t oldEnd = 0;
        std::pair<std::size_t, std::size_t> tableSkip{0, 0}; ///< поля, уже разобранные как таблицы
        std::pair<std::size_t, std::size_t> fixupSkip{0, 0}; ///< поля, куда компоновщик вписал адреса
    };
    std::vector<CarriedInfo> carriedInfo;
    const auto pushCarry = [&](const std::string& name, std::size_t begin, std::size_t end,
                               std::vector<Arch14Fixup> fixups = {},
                               std::pair<std::size_t, std::size_t> tableSkip = {}) {
        blocks.push_back(carryBlock(name, payload, begin, end, std::move(fixups)));
        carriedInfo.push_back({name, begin, end, tableSkip, {}});
    };

    for (const std::size_t s : kOpaqueSlots)
        if (ranges[s]) pushCarry("carry:slot:" + std::to_string(s), ranges[s]->begin, ranges[s]->end);
    blocks.insert(blocks.end(), irBlocks->begin(), irBlocks->end());
    blocks.insert(blocks.end(), modesGroup.begin(), modesGroup.end());
    pushCarry("carry:slot6", ranges[6]->begin, ranges[6]->end);
    if (slot7Block) {
        blocks.push_back(std::move(*slot7Block));
        carriedInfo.push_back({"carry:slot:7", ranges[7]->begin, ranges[7]->end, {2, 2 + 3 * slot7Count},
                               {2, 2 + 3 * slot7Count}});
    }
    blocks.push_back(listsBlock);
    blocks.insert(blocks.end(), contextObjectBlocks.begin(), contextObjectBlocks.end());
    blocks.insert(blocks.end(), programsGroup.begin(), programsGroup.end());
    if (ranges[12]) {
        const std::size_t count = payload[ranges[12]->begin];
        pushCarry("carry:slot:12", ranges[12]->begin, ranges[12]->end, {}, {1, 1 + 3 * count});
    }
    blocks.insert(blocks.end(), stateBlocks.begin(), stateBlocks.end());
    if (ranges[14]) {
        const std::size_t count = payload[ranges[14]->begin];
        pushCarry("carry:slot:14", ranges[14]->begin, ranges[14]->end, {}, {1, 1 + 3 * count});
    }
    if (slot15Block) {
        blocks.push_back(std::move(*slot15Block));
        carriedInfo.push_back({"carry:slot:15", ranges[15]->begin, ranges[15]->end, {1, 1 + 3 * slot15Count},
                               {1, 1 + 3 * slot15Count}});
    }
    if (ranges[16]) {
        const std::size_t count = payload[ranges[16]->begin];
        pushCarry("carry:slot:16", ranges[16]->begin, ranges[16]->end, {}, {1, 1 + 3 * count});
    }
    blocks.push_back(picturesBlock);

    for (const std::size_t s : kOpaqueSlots)
        if (ranges[s]) layout.sections[s] = Arch14Reference{"carry:slot:" + std::to_string(s), 0};
    layout.sections[4] = Arch14Reference{"ir:flat", 0};
    layout.sections[5] = Arch14Reference{"ir:devices", 0};
    layout.sections[6] = Arch14Reference{"screens:modes", 0};
    if (slot7Block) layout.sections[7] = Arch14Reference{"carry:slot:7", 0};
    layout.sections[8] = Arch14Reference{"screens:lists", 0};
    layout.sections[9] = Arch14Reference{"runtime:contexts", 0};
    layout.sections[10] = Arch14Reference{"runtime:objects", 0};
    layout.sections[11] = Arch14Reference{"screens:programs", 0};
    if (ranges[12]) layout.sections[12] = Arch14Reference{"carry:slot:12", 0};
    layout.sections[13] = Arch14Reference{"runtime:states", 0};
    if (ranges[14]) layout.sections[14] = Arch14Reference{"carry:slot:14", 0};
    if (slot15Block) layout.sections[15] = Arch14Reference{"carry:slot:15", 0};
    if (ranges[16]) layout.sections[16] = Arch14Reference{"carry:slot:16", 0};
    layout.sections[17] = Arch14Reference{"screens:pictures", 0};

    auto built = buildArch14Image(layout);
    if (!built) return std::unexpected(built.error());
    Arch14CompileResult result;
    result.image = std::move(*built);
    result.report = std::move(report);

    // Смещения размещения: та же арифметика, что у компоновщика, — отчёт описывает
    // настоящий образ, а не расчёт.
    std::map<std::string, std::size_t> placedAt;
    std::size_t offset = kHeaderSize + layout.prefix.size();
    for (const auto& block : blocks) {
        if (block.keepInWindow) {
            const std::size_t inWindow = (kArch14Base + offset) % kWindow;
            if (block.bytes.size() > kWindow - inWindow) offset += kWindow - inWindow;
        }
        placedAt.emplace(block.name, offset);
        offset += block.bytes.size();
    }

    // Префикс и каждый перенесённый блок — байт-в-байт, кроме полей fixup'ов:
    // туда компоновщик вписал новые адреса, и это единственное расхождение.
    const auto verbatim = [&](const std::string& name, std::size_t oldBegin, std::size_t oldEnd,
                              std::size_t newBegin, std::size_t fixupFrom, std::size_t fixupTo) -> Result<void> {
        const std::size_t size = oldEnd - oldBegin;
        if (newBegin + size > result.image.size())
            return makeError(ErrorCode::Format, "arch14 compile: carried block %1 was not placed verbatim",
                             {name});
        const auto same = [&](std::size_t from, std::size_t to) {
            return std::equal(payload.begin() + static_cast<std::ptrdiff_t>(oldBegin + from),
                              payload.begin() + static_cast<std::ptrdiff_t>(oldBegin + to),
                              result.image.begin() + static_cast<std::ptrdiff_t>(newBegin + from));
        };
        if (!same(0, fixupFrom) || !same(fixupTo, size))
            return makeError(ErrorCode::Format, "arch14 compile: carried block %1 was not placed verbatim",
                             {name});
        result.report.carried.push_back({name, oldBegin, oldEnd, newBegin, fixupFrom, fixupTo});
        return {};
    };
    if (auto checked = verbatim("prefix", kHeaderSize, prefixEnd, kHeaderSize, 0, 0); !checked)
        return std::unexpected(checked.error());
    for (const auto& info : carriedInfo) {
        const auto at = placedAt.find(info.name);
        if (at == placedAt.end())
            return makeError(ErrorCode::Format, "arch14 compile: internal error, block %1 was not placed",
                             {info.name});
        if (auto checked = verbatim(info.name, info.oldBegin, info.oldEnd, at->second,
                                    info.fixupSkip.first, info.fixupSkip.second);
            !checked)
            return std::unexpected(checked.error());
    }

    // Мёртвые данные и висячие окна — в отчёт, явно.
    std::vector<std::pair<std::size_t, std::size_t>> moved;
    for (const auto& range : ranges)
        if (range) moved.emplace_back(range->begin, range->end);
    const auto windowsInto = [&](std::span<const std::uint8_t> body, std::size_t skipFrom,
                                 std::size_t skipTo) {
        std::size_t hits = 0;
        for (std::size_t i = 0; i + 3 <= body.size(); ++i) {
            if (i >= skipFrom && i < skipTo) continue;
            const std::uint32_t value = static_cast<std::uint32_t>(body[i]) |
                                        (static_cast<std::uint32_t>(body[i + 1]) << 8) |
                                        (static_cast<std::uint32_t>(body[i + 2]) << 16);
            if (value < kArch14Base + kHeaderSize || value >= kArch14Base + payload.size() - 6) continue;
            const std::size_t pos = value - kArch14Base;
            for (const auto& [lo, hi] : moved)
                if (lo <= pos && pos < hi) {
                    ++hits;
                    break;
                }
        }
        return hits;
    };
    for (const auto& info : carriedInfo) {
        if (info.name == "carry:slot6") continue; // старая копия режимов: окна внутри неё — мёртвый хвост
        const std::size_t hits =
            windowsInto(payload.subspan(info.oldBegin, info.oldEnd - info.oldBegin),
                        info.tableSkip.first, info.tableSkip.second);
        if (hits != 0)
            result.report.notes.push_back(
                info.name + ": " + std::to_string(hits) +
                " u24-sized windows resemble addresses of rebuilt or moved sections; carried verbatim, "
                "not re-resolved");
    }
    result.report.notes.push_back(
        "The prefix is carried verbatim at 0x5f: its old IR records and old screen program bodies are "
        "dead data for the rebuilt image; references from carried slots 12/14/16 into it stay valid "
        "because the prefix keeps its address.");
    result.report.notes.push_back(
        "The old slot 6 region is carried verbatim for the slot 7 fixups: rebuilt modes live in separate "
        "blocks, and the modes copy inside the carried region is unreferenced by the new image.");
    result.report.notes.push_back(
        "This is a compilation artifact, not a writable configuration: dead data stays in the image and "
        "execution semantics are not checked.");

    auto newEnd = readU24(result.image, 4);
    if (!newEnd) return std::unexpected(newEnd.error());
    result.report.newEndAddress = *newEnd;
    return result;
}

} // namespace harmony::formats
