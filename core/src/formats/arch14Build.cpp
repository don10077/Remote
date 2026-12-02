/** @file arch14Build.cpp
 * @brief Компоновщик arch 14 и кодек записей ИК-команд.
 * Формат: harmony-explorations/reference/config-format (MIT), локальная копия;
 * описание записей и ограничения окна: Afterglow (GPL-3.0),
 * backends/_gspm/shared/records.py и backends/harmony_650/link.py.
 * Реализация независимая: явные перемещения вместо двух вызовов генератора.
 */
#include "harmony/core/formats/arch14Build.h"
#include "harmony/core/formats/container.h"

#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace harmony::formats {
namespace {
constexpr std::size_t kWindow = 0x10000;
constexpr std::size_t kHeaderSize = 0x5f;
constexpr std::size_t kAddressLimit = 0x1000000;
constexpr std::size_t kDecodedItemLimit = 1'000'000;

/// Записывает число в заранее проверенное поле little endian.
void put(Bytes& bytes, std::size_t at, std::uint32_t value, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i)
        bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
}

/// Ограниченный читатель ссылок и индексов; читает только до контрольной суммы.
class ImageReader {
public:
    ImageReader(std::span<const std::uint8_t> bytes, const Container& frame)
        : bytes_(bytes), frame_(frame) {}

    /// Ограничивает суммарное раскрытие общих ссылок в повреждённом образе.
    void consume(std::size_t count) const {
        if (count > kDecodedItemLimit - decodedItems_)
            throw std::runtime_error("arch14: decoded structures exceed the item limit");
        decodedItems_ += count;
    }

    /// Проверяет диапазон без переполнения сложения.
    void need(std::size_t at, std::size_t size) const {
        if (at < kHeaderSize || at > frame_.checksumOffset || size > frame_.checksumOffset - at)
            throw std::runtime_error("arch14: command data outside the image");
    }
    /// Читает целое заданной ширины.
    std::uint32_t number(std::size_t at, std::size_t width) const {
        need(at, width);
        std::uint32_t value = 0;
        for (std::size_t i = 0; i < width; ++i) value |= std::uint32_t(bytes_[at + i]) << (8 * i);
        return value;
    }
    /// Читает обязательную ссылку на тело образа.
    std::size_t pointer(std::size_t at) const {
        const auto address = number(at, 3);
        if (address < kArch14Base) throw std::runtime_error("arch14: pointer below image base");
        const auto offset = static_cast<std::size_t>(address - kArch14Base);
        need(offset, 1);
        return offset;
    }
    /// Читает индекс с ограничением числа элементов по ширине ID команды/устройства.
    std::vector<std::size_t> index(std::size_t at, std::size_t width, std::size_t limit) const {
        const auto count = number(at, width);
        if (count > limit) throw std::runtime_error("arch14: too many indexed commands or devices");
        consume(count);
        need(at + width, 3 * count);
        std::vector<std::size_t> out;
        for (std::size_t i = 0; i < count; ++i) out.push_back(pointer(at + width + 3 * i));
        return out;
    }
    /// Распаковывает фазу, не теряя начальные паузы и соседние слова одного знака.
    std::vector<std::uint16_t> waveform(std::size_t at, unsigned encoding) const {
        std::vector<std::uint16_t> out;
        if (encoding == 1) {
            for (std::size_t i = 0; i < 8192; ++i) {
                const auto value = number(at + 2 * i, 2);
                if (!value) return out;
                consume(1);
                out.push_back(static_cast<std::uint16_t>(value));
            }
            throw std::runtime_error("arch14: unterminated waveform");
        }
        if (encoding != 5) throw std::runtime_error("arch14: unsupported waveform encoding");
        const auto dictionary = pointer(at);
        const auto symbols = index(dictionary, 1, 255);
        const auto count = number(at + 3, 2);
        need(at + 5, count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto symbol = number(at + 5 + i, 1);
            if (symbol >= symbols.size()) throw std::runtime_error("arch14: invalid waveform symbol");
            const auto words = number(symbols[symbol], 2);
            if (words > 8191 || out.size() + words > 8191)
                throw std::runtime_error("arch14: waveform exceeds raw encoding limit");
            need(symbols[symbol] + 2, 2 * words);
            consume(words);
            for (std::size_t j = 0; j < words; ++j) {
                const auto word = number(symbols[symbol] + 2 + 2 * j, 2);
                if (!word) throw std::runtime_error("arch14: zero word cannot be converted to raw encoding");
                out.push_back(static_cast<std::uint16_t>(word));
            }
        }
        return out;
    }
    /// Читает полную запись по ссылке из индекса (ссылка указывает на байт encoding).
    Arch14IrCommand command(std::size_t classAt) const {
        if (classAt < kHeaderSize + 11) throw std::runtime_error("arch14: truncated IR record");
        const auto at = classAt - 11;
        need(at, 25);
        if (pointer(at + 12) != at + 4) throw std::runtime_error("arch14: IR self pointer mismatch");
        const auto encoding = number(classAt, 1);
        if (encoding != 1 && encoding != 5) throw std::runtime_error("arch14: unsupported IR encoding");
        const auto count = number(at + 15, 1);
        if (count != 1 && count != 2) throw std::runtime_error("arch14: invalid toggle variant count");
        need(at + 16, count * 9);
        Arch14IrCommand result;
        std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(at), 5, result.prefix.begin());
        result.periodNs = number(at + 5, 3);
        result.halfPeriodNs = number(at + 8, 3);
        for (std::size_t i = 0; i < count; ++i) {
            Arch14IrVariant variant;
            const auto phase = at + 16 + 9 * i;
            variant.press = waveform(pointer(phase), encoding);
            if (number(phase + 3, 3)) variant.hold = waveform(pointer(phase + 3), encoding);
            if (number(phase + 6, 3)) variant.release = waveform(pointer(phase + 6), encoding);
            result.variants.push_back(std::move(variant));
        }
        return result;
    }
private:
    std::span<const std::uint8_t> bytes_;
    const Container& frame_;
    mutable std::size_t decodedItems_ = 0;
};

/// Размер инструкции экрана без адресов; неизвестный opcode не угадывается.
Result<std::size_t> screenInstructionSize(const Arch14ScreenInstruction& instruction) {
    switch (instruction.opcode) {
    case 0:
        return 1;
    case 1:
        return 7;
    case 2:
    case 4:
        return 6;
    case 3:
        return 10;
    case 5: {
        for (std::size_t i = 0; i < instruction.text.size();) {
            if (!instruction.text[i])
                return makeError(ErrorCode::Format, "arch14: inline text contains a standalone zero");
            i += (instruction.text[i] & 0x80) ? 2 : 1;
            if (i > instruction.text.size())
                return makeError(ErrorCode::Format, "arch14: inline text ends inside a wide code");
        }
        return 4 + instruction.text.size();
    }
    case 16:
        return 2;
    case 17:
        return 4;
    case 18:
        if (instruction.state > 0xff || instruction.cases.size() > 255 || instruction.ranges.size() > 255)
            return makeError(ErrorCode::Format, "arch14: opcode 18 field exceeds one byte");
        for (const auto& branch : instruction.cases)
            if (branch.value > 0xff)
                return makeError(ErrorCode::Format, "arch14: opcode 18 case value exceeds one byte");
        for (const auto& branch : instruction.ranges)
            if (branch.low > 0xff || branch.high > 0xff)
                return makeError(ErrorCode::Format, "arch14: opcode 18 range exceeds one byte");
        return 4 + 4 * instruction.cases.size() + 5 * instruction.ranges.size();
    case 19:
        if (instruction.state > 0xff || instruction.cases.size() > 0xffff || instruction.ranges.size() > 0xffff)
            return makeError(ErrorCode::Format, "arch14: opcode 19 state or count exceeds its width");
        return 6 + 5 * instruction.cases.size() + 7 * instruction.ranges.size();
    case 20:
        return 4;
    default:
        return makeError(ErrorCode::Format, "arch14: unsupported screen opcode %1",
                         {std::to_string(instruction.opcode)});
    }
}

/// Кодирует список тегов в одной из двух форм, не меняя порядок записей.
Result<Bytes> encodeTaggedList(const Arch14TaggedList& list) {
    if (list.entries.size() > 255)
        return makeError(ErrorCode::Format, "arch14: tagged list exceeds one byte of entries");
    if (!list.longForm && list.entries.empty())
        return makeError(ErrorCode::Format, "arch14: an empty tagged list must use the long form");
    Bytes bytes;
    if (list.longForm) {
        bytes.push_back(0);
        bytes.push_back(static_cast<std::uint8_t>(list.entries.size()));
    } else {
        bytes.push_back(static_cast<std::uint8_t>(list.entries.size()));
    }
    for (const auto& entry : list.entries) {
        if (entry.flags.has_value() != list.longForm)
            return makeError(ErrorCode::Format, "arch14: tagged entry flags do not match the list form");
        if (entry.flags) bytes.push_back(*entry.flags);
        bytes.push_back(entry.tag);
        bytes.push_back(static_cast<std::uint8_t>(entry.action.operand));
        bytes.push_back(static_cast<std::uint8_t>(entry.action.operand >> 8));
        bytes.push_back(entry.action.opcode);
    }
    return bytes;
}
} // namespace

Result<Bytes> buildArch14Image(const Arch14Layout& layout) {
    if (layout.capacity < kHeaderSize + 6 || layout.capacity > kAddressLimit - kArch14Base)
        return makeError(ErrorCode::Format, "arch14: invalid image capacity");
    const auto bodyLimit = layout.capacity - 6;
    if (layout.prefix.size() > bodyLimit - kHeaderSize)
        return makeError(ErrorCode::Format, "arch14: prefix exceeds image capacity");
    Bytes out(kHeaderSize, 0);
    std::copy_n("GSPM", 4, out.begin());
    out[9] = 20;
    std::copy_n("LWJL", 4, out.begin() + 0x5b);
    out.insert(out.end(), layout.prefix.begin(), layout.prefix.end());
    std::map<std::string, std::pair<std::size_t, std::size_t>> placed;
    for (const auto& block : layout.blocks) {
        if (block.name.empty() || placed.contains(block.name) || block.bytes.empty())
            return makeError(ErrorCode::Format, "arch14: duplicate, unnamed or empty block %1", {block.name});
        if (block.keepInWindow) {
            if (block.bytes.size() > kWindow)
                return makeError(ErrorCode::Format, "arch14: block exceeds a 64 KiB window: %1", {block.name});
            const auto offsetInWindow = (kArch14Base + out.size()) % kWindow;
            if (block.bytes.size() > kWindow - offsetInWindow) {
                const auto padding = kWindow - offsetInWindow;
                if (padding > bodyLimit - out.size())
                    return makeError(ErrorCode::Format, "arch14: alignment exceeds image capacity");
                out.resize(out.size() + padding, 0);
            }
        }
        if (block.bytes.size() > bodyLimit - out.size())
            return makeError(ErrorCode::Format, "arch14: blocks exceed image capacity");
        placed.emplace(block.name, std::pair{out.size(), block.bytes.size()});
        out.insert(out.end(), block.bytes.begin(), block.bytes.end());
    }
    const auto addressOf = [&](const Arch14Reference& ref) -> Result<std::uint32_t> {
        const auto found = placed.find(ref.block);
        if (found == placed.end() || ref.offset >= found->second.second)
            return makeError(ErrorCode::Format, "arch14: unresolved block reference %1", {ref.block});
        return static_cast<std::uint32_t>(kArch14Base + found->second.first + ref.offset);
    };
    for (const auto& block : layout.blocks) {
        std::set<std::size_t> occupied;
        for (const auto& fixup : block.fixups) {
            if (fixup.offset > block.bytes.size() || block.bytes.size() - fixup.offset < 3)
                return makeError(ErrorCode::Format, "arch14: pointer field outside block %1", {block.name});
            for (std::size_t i = 0; i < 3; ++i)
                if (!occupied.insert(fixup.offset + i).second)
                    return makeError(ErrorCode::Format, "arch14: overlapping pointer fields in %1", {block.name});
            const auto address = addressOf(fixup.target);
            if (!address) return std::unexpected(address.error());
            put(out, placed.at(block.name).first + fixup.offset, *address, 3);
        }
    }
    std::uint32_t previous = 0;
    for (std::size_t i = 0; i < layout.sections.size(); ++i) {
        if (!layout.sections[i]) continue;
        const auto address = addressOf(*layout.sections[i]);
        if (!address) return std::unexpected(address.error());
        if (*address <= previous) return makeError(ErrorCode::Format, "arch14: section pointers are not ascending");
        previous = *address;
        put(out, kContainerTableOffset + 4 * i + 1, *address, 3);
    }
    const auto checksumAt = out.size();
    out.resize(out.size() + 6, 0);
    put(out, 4, static_cast<std::uint32_t>(kArch14Base + checksumAt + 2), 4);
    put(out, checksumAt, containerChecksum(out, checksumAt), 2);
    std::copy_n("PTYY", 4, out.begin() + static_cast<std::ptrdiff_t>(checksumAt + 2));
    if (auto checked = parseContainer(out); !checked) return std::unexpected(checked.error());
    return out;
}

Result<std::vector<Arch14Block>> buildArch14Command(const std::string& name, const Arch14IrCommand& command) {
    if (name.empty() || command.variants.empty() || command.variants.size() > 2)
        return makeError(ErrorCode::Format, "arch14: an IR command needs a name and one or two variants");
    if (command.periodNs > 0xffffff || command.halfPeriodNs > 0xffffff ||
        command.halfPeriodNs > command.periodNs)
        return makeError(ErrorCode::Format, "arch14: invalid IR carrier parameters");
    Arch14Block record{.name = name + ":record", .bytes = Bytes(16 + 9 * command.variants.size(), 0), .fixups = {}};
    std::copy(command.prefix.begin(), command.prefix.end(), record.bytes.begin());
    put(record.bytes, 5, command.periodNs, 3);
    put(record.bytes, 8, command.halfPeriodNs, 3);
    record.bytes[11] = 1;
    record.bytes[15] = static_cast<std::uint8_t>(command.variants.size());
    record.fixups.push_back({12, {record.name, 4}});
    std::vector<Arch14Block> phases;
    for (std::size_t i = 0; i < command.variants.size(); ++i) {
        const auto& variant = command.variants[i];
        if (variant.press.empty()) return makeError(ErrorCode::Format, "arch14: empty press waveform");
        const std::array<const std::vector<std::uint16_t>*, 3> waves{
            &variant.press, variant.hold ? &*variant.hold : nullptr, variant.release ? &*variant.release : nullptr};
        for (std::size_t j = 0; j < waves.size(); ++j) {
            if (!waves[j]) continue;
            if (waves[j]->size() > 8191 || std::ranges::find(*waves[j], 0) != waves[j]->end())
                return makeError(ErrorCode::Format, "arch14: waveform too long or contains a terminator");
            Arch14Block phase{.name = name + ":phase:" + std::to_string(i) + ":" + std::to_string(j),
                              .bytes = Bytes(2 * (waves[j]->size() + 1), 0), .fixups = {}};
            for (std::size_t k = 0; k < waves[j]->size(); ++k) put(phase.bytes, 2 * k, (*waves[j])[k], 2);
            record.fixups.push_back({16 + 9 * i + 3 * j, {phase.name, 0}});
            phases.push_back(std::move(phase));
        }
    }
    phases.insert(phases.begin(), std::move(record));
    return phases;
}

Result<std::vector<std::vector<Arch14IrCommand>>> readArch14Commands(std::span<const std::uint8_t> payload) {
    auto frame = parseContainer(payload);
    if (!frame) return std::unexpected(frame.error());
    if (frame->family->architecture != 14 || frame->base != kArch14Base || !frame->sections[5])
        return makeError(ErrorCode::Format, "arch14: expected the native command table at base 0x030000");
    try {
        ImageReader reader(payload, *frame);
        std::vector<std::vector<Arch14IrCommand>> devices;
        for (const auto device : reader.index(*frame->sections[5], 1, 255)) {
            auto& commands = devices.emplace_back();
            for (const auto command : reader.index(device + 1, 2, 256)) commands.push_back(reader.command(command));
        }
        return devices;
    } catch (const std::runtime_error& error) {
        return makeError(ErrorCode::Format, error.what());
    }
}

Result<std::vector<Arch14Block>> buildArch14Commands(
    const std::string& name, const std::vector<std::vector<Arch14IrCommand>>& devices,
    std::uint32_t firstStatusScreen) {
    if (name.empty() || devices.size() > 255 || firstStatusScreen > 0xffffff - 29)
        return makeError(ErrorCode::Format, "arch14: invalid device table name or count");
    Arch14Block table{.name = name + ":devices", .bytes = Bytes(1 + 3 * devices.size(), 0), .fixups = {}};
    table.bytes[0] = static_cast<std::uint8_t>(devices.size());
    Arch14Block flat{.name = name + ":flat", .bytes = Bytes(125, 0), .fixups = {}};
    // Последний байт последней записи не хранится: измеренный заголовок занимает 125 байт.
    put(flat.bytes, 0, firstStatusScreen, 3);
    put(flat.bytes, 3, 30, 3);
    for (std::size_t i = 0; i < 30; ++i) {
        put(flat.bytes, 6 + 4 * i, firstStatusScreen + static_cast<std::uint32_t>(i), 3);
        if (i < 29) flat.bytes[9 + 4 * i] = static_cast<std::uint8_t>(i + 1);
    }
    std::vector<Arch14Block> blocks;
    for (std::size_t i = 0; i < devices.size(); ++i) {
        if (devices[i].size() > 256) return makeError(ErrorCode::Format, "arch14: command ID exceeds one byte");
        const auto deviceName = name + ":device:" + std::to_string(i);
        const auto deviceAt = flat.bytes.size();
        flat.bytes.resize(deviceAt + 3 + 3 * devices[i].size(), 0);
        // Байт перед индексом команд — reserved; число команд хранится как u16.
        put(flat.bytes, deviceAt + 1, static_cast<std::uint32_t>(devices[i].size()), 2);
        table.fixups.push_back({1 + 3 * i, {flat.name, deviceAt}});
        for (std::size_t j = 0; j < devices[i].size(); ++j) {
            const auto commandName = deviceName + ":command:" + std::to_string(j);
            auto command = buildArch14Command(commandName, devices[i][j]);
            if (!command) return wrapError(command.error(), "cannot build device %1 command %2", {std::to_string(i), std::to_string(j)});
            flat.fixups.push_back({deviceAt + 3 + 3 * j, {commandName + ":record", 11}});
            for (auto& block : *command) blocks.push_back(std::move(block));
        }
    }
    blocks.insert(blocks.begin(), std::move(table));
    blocks.insert(blocks.begin(), std::move(flat));
    return blocks;
}
Result<Arch14Runtime> readArch14Runtime(std::span<const std::uint8_t> payload) {
    const auto frame = parseContainer(payload);
    if (!frame) return std::unexpected(frame.error());
    if (frame->family->architecture != 14 || frame->base != kArch14Base ||
        !frame->sections[9] || !frame->sections[10] || !frame->sections[13])
        return makeError(ErrorCode::Format, "arch14: missing native runtime tables");
    try {
        ImageReader reader(payload, *frame);
        const auto atom = [&](std::size_t at) -> Arch14Atom {
            return {static_cast<std::uint16_t>(reader.number(at, 2)),
                    static_cast<std::uint8_t>(reader.number(at + 2, 1))};
        };
        Arch14Runtime runtime;
        for (const auto at : reader.index(*frame->sections[9], 1, 255)) {
            Arch14Context context;
            std::size_t count = reader.number(at, 1);
            context.longForm = count == 0;
            if (context.longForm) count = reader.number(at + 1, 1);
            const std::size_t width = context.longForm ? 5 : 4;
            const std::size_t begin = at + (context.longForm ? 2 : 1);
            reader.need(begin, width * count);
            reader.consume(count);
            for (std::size_t i = 0; i < count; ++i) {
                const auto row = begin + width * i;
                Arch14Key key;
                if (context.longForm) key.flags = static_cast<std::uint8_t>(reader.number(row, 1));
                const auto scanAt = row + (context.longForm ? 1 : 0);
                key.scan = static_cast<std::uint8_t>(reader.number(scanAt, 1));
                key.action = atom(scanAt + 1);
                context.keys.push_back(key);
            }
            runtime.contexts.push_back(std::move(context));
        }
        for (const auto at : reader.index(*frame->sections[10], 2, 65535)) {
            const auto count = reader.number(at, 1);
            reader.need(at + 1, 3 * count);
            reader.consume(count);
            auto& objects = runtime.objects.emplace_back();
            for (std::size_t i = 0; i < count; ++i) objects.push_back(atom(at + 1 + 3 * i));
        }
        const auto table = *frame->sections[13];
        const auto count = reader.number(table, 2);
        for (std::size_t i = 0; i < runtime.stateHeader.size(); ++i)
            runtime.stateHeader[i] = static_cast<std::uint16_t>(reader.number(table + 2 + 2 * i, 2));
        reader.need(table + 8, 3 * count);
        reader.consume(count);
        for (std::size_t i = 0; i < count; ++i) {
            const auto at = reader.pointer(table + 8 + 3 * i);
            Arch14State state;
            state.initial = static_cast<std::uint16_t>(reader.number(at, 2));
            state.limit = static_cast<std::uint16_t>(reader.number(at + 2, 2));
            const auto transitions = reader.number(at + 4, 2);
            state.padding = static_cast<std::uint8_t>(reader.number(at + 6, 1));
            reader.need(at + 7, 8 * transitions);
            reader.consume(transitions);
            for (std::size_t j = 0; j < transitions; ++j) {
                const auto row = at + 7 + 8 * j;
                state.transitions.push_back({static_cast<std::uint8_t>(reader.number(row, 1)),
                    static_cast<std::uint16_t>(reader.number(row + 1, 2)),
                    static_cast<std::uint16_t>(reader.number(row + 3, 2)), atom(row + 5)});
            }
            runtime.states.push_back(std::move(state));
        }
        return runtime;
    } catch (const std::runtime_error& error) {
        return makeError(ErrorCode::Format, error.what());
    }
}

Result<std::vector<Arch14Block>> buildArch14Runtime(const std::string& name, const Arch14Runtime& runtime) {
    if (name.empty() || runtime.contexts.size() > 255 || runtime.objects.size() > 65535 || runtime.states.size() > 65535)
        return makeError(ErrorCode::Format, "arch14: invalid runtime table name or count");
    const auto writeAtom = [](Bytes& bytes, std::size_t at, const Arch14Atom& atom) {
        put(bytes, at, atom.operand, 2);
        bytes[at + 2] = atom.opcode;
    };
    const auto index = [&](std::string suffix, std::size_t count, std::size_t width, std::size_t head) {
        Arch14Block block{.name = name + suffix, .bytes = Bytes(head + 3 * count, 0), .fixups = {}};
        put(block.bytes, 0, static_cast<std::uint32_t>(count), width);
        for (std::size_t i = 0; i < count; ++i)
            block.fixups.push_back({head + 3 * i, {block.name + ":" + std::to_string(i), 0}});
        return block;
    };
    std::vector<Arch14Block> blocks;
    blocks.push_back(index(":contexts", runtime.contexts.size(), 1, 1));
    for (std::size_t i = 0; i < runtime.contexts.size(); ++i) {
        const auto& context = runtime.contexts[i];
        if (context.keys.size() > 255 || (!context.longForm && context.keys.empty()))
            return makeError(ErrorCode::Format, "arch14: invalid context size or form");
        const std::size_t head = context.longForm ? 2 : 1;
        const std::size_t width = context.longForm ? 5 : 4;
        Arch14Block block{.name = name + ":contexts:" + std::to_string(i),
                          .bytes = Bytes(head + width * context.keys.size(), 0), .fixups = {}};
        block.bytes[head - 1] = static_cast<std::uint8_t>(context.keys.size());
        for (std::size_t j = 0; j < context.keys.size(); ++j) {
            const auto& key = context.keys[j];
            if (key.flags.has_value() != context.longForm)
                return makeError(ErrorCode::Format, "arch14: context flags do not match its form");
            auto at = head + width * j;
            if (key.flags) block.bytes[at++] = *key.flags;
            block.bytes[at] = key.scan;
            writeAtom(block.bytes, at + 1, key.action);
        }
        blocks.push_back(std::move(block));
    }
    blocks.push_back(index(":objects", runtime.objects.size(), 2, 2));
    for (std::size_t i = 0; i < runtime.objects.size(); ++i) {
        const auto& object = runtime.objects[i];
        if (object.size() > 255) return makeError(ErrorCode::Format, "arch14: object exceeds the instruction limit");
        Arch14Block block{.name = name + ":objects:" + std::to_string(i),
                          .bytes = Bytes(1 + 3 * object.size(), 0), .fixups = {}};
        block.bytes[0] = static_cast<std::uint8_t>(object.size());
        for (std::size_t j = 0; j < object.size(); ++j) writeAtom(block.bytes, 1 + 3 * j, object[j]);
        blocks.push_back(std::move(block));
    }
    auto states = index(":states", runtime.states.size(), 2, 8);
    for (std::size_t i = 0; i < runtime.stateHeader.size(); ++i) put(states.bytes, 2 + 2 * i, runtime.stateHeader[i], 2);
    blocks.push_back(std::move(states));
    for (std::size_t i = 0; i < runtime.states.size(); ++i) {
        const auto& state = runtime.states[i];
        if (state.transitions.size() > 65535)
            return makeError(ErrorCode::Format, "arch14: too many state transitions");
        Arch14Block block{.name = name + ":states:" + std::to_string(i),
                          .bytes = Bytes(7 + 8 * state.transitions.size(), 0), .fixups = {}};
        put(block.bytes, 0, state.initial, 2);
        put(block.bytes, 2, state.limit, 2);
        put(block.bytes, 4, static_cast<std::uint32_t>(state.transitions.size()), 2);
        block.bytes[6] = state.padding;
        for (std::size_t j = 0; j < state.transitions.size(); ++j) {
            const auto at = 7 + 8 * j;
            const auto& transition = state.transitions[j];
            block.bytes[at] = transition.flags;
            put(block.bytes, at + 1, transition.from, 2);
            put(block.bytes, at + 3, transition.to, 2);
            writeAtom(block.bytes, at + 5, transition.action);
        }
        blocks.push_back(std::move(block));
    }
    return blocks;
}

Result<Arch14Screens> readArch14Screens(std::span<const std::uint8_t> payload) {
    const auto frame = parseContainer(payload);
    if (!frame) return std::unexpected(frame.error());
    if (frame->family->architecture != 14 || frame->base != kArch14Base || !frame->sections[6] ||
        !frame->sections[8] || !frame->sections[11] || !frame->sections[17])
        return makeError(ErrorCode::Format, "arch14: missing native screen tables");
    const auto listsRange = containerSectionRange(*frame, 8);
    const auto picturesRange = containerSectionRange(*frame, 17);
    if (!listsRange || !picturesRange || picturesRange->end - picturesRange->begin < 2)
        return makeError(ErrorCode::Format, "arch14: invalid native screen section range");
    try {
        ImageReader reader(payload, *frame);
        Arch14Screens screens;

        /// Читает список тегов и возвращает его длину в байтах.
        const auto readList = [&](std::size_t at) {
            const auto lead = reader.number(at, 1);
            Arch14TaggedList list;
            list.longForm = lead == 0;
            const std::size_t count = list.longForm ? reader.number(at + 1, 1) : lead;
            const std::size_t width = list.longForm ? 5 : 4;
            const std::size_t begin = at + (list.longForm ? 2 : 1);
            reader.need(begin, width * count);
            reader.consume(count);
            for (std::size_t i = 0; i < count; ++i) {
                auto row = begin + width * i;
                Arch14TaggedEntry entry;
                if (list.longForm) entry.flags = static_cast<std::uint8_t>(reader.number(row++, 1));
                entry.tag = static_cast<std::uint8_t>(reader.number(row, 1));
                entry.action.operand = static_cast<std::uint16_t>(reader.number(row + 1, 2));
                entry.action.opcode = static_cast<std::uint8_t>(reader.number(row + 3, 1));
                list.entries.push_back(entry);
            }
            const auto length = (list.longForm ? 2u : 1u) + width * count;
            return std::pair{std::move(list), length};
        };

        const auto startupAt = listsRange->begin;
        if (startupAt >= listsRange->end)
            throw std::runtime_error("arch14: slot 8 has no startup list");
        const auto startupCount = reader.number(startupAt, 1);
        if (startupCount > listsRange->end - startupAt - 1)
            throw std::runtime_error("arch14: startup list crosses slot 8");
        reader.consume(startupCount);
        for (std::size_t i = 0; i < startupCount; ++i) {
            const auto at = startupAt + 1 + 3 * i;
            screens.startup.push_back({static_cast<std::uint16_t>(reader.number(at, 2)),
                                       static_cast<std::uint8_t>(reader.number(at + 2, 1))});
        }

        const auto modesAt = *frame->sections[6];
        const auto modeCount = reader.number(modesAt, 3);
        reader.consume(modeCount);
        reader.need(modesAt + 3, 3 * modeCount);
        for (std::size_t i = 0; i < modeCount; ++i) {
            const auto discriminator = reader.pointer(modesAt + 3 + 3 * i);
            Arch14Mode mode;
            mode.kind = static_cast<std::uint8_t>(reader.number(discriminator, 1));
            const auto start = reader.pointer(discriminator + 1);
            const auto pages = reader.number(discriminator + 4, 2);
            reader.need(discriminator + 6, 3 * pages);
            reader.consume(pages);
            auto parsed = readList(start);
            mode.list = std::move(parsed.first);
            for (std::size_t j = 0; j < pages; ++j) {
                const auto record = reader.pointer(discriminator + 6 + 3 * j);
                const auto listAt = reader.pointer(record);
                const auto programAt = reader.pointer(record + 3);
                if (listAt < listsRange->begin || listAt >= listsRange->end)
                    throw std::runtime_error("arch14: page list outside slot 8");
                auto [pageList, pageLength] = readList(listAt);
                if (pageLength > listsRange->end - listAt)
                    throw std::runtime_error("arch14: page list crosses slot 8");
                Arch14ModePage page;
                page.list = std::move(pageList);
                page.program = programAt; // адрес; ниже заменяется индексом пула
                mode.pages.push_back(std::move(page));
            }
            screens.modes.push_back(std::move(mode));
        }

        const auto tableAt = *frame->sections[11];
        const auto tableCount = reader.number(tableAt, 2);
        reader.need(tableAt + 2, 3 * tableCount);
        reader.consume(tableCount);
        std::vector<std::size_t> tableAddresses;
        for (std::size_t i = 0; i < tableCount; ++i)
            tableAddresses.push_back(reader.pointer(tableAt + 2 + 3 * i));

        screens.pictures.assign(payload.begin() + static_cast<std::ptrdiff_t>(picturesRange->begin),
                                payload.begin() + static_cast<std::ptrdiff_t>(picturesRange->end));
        const auto bankStart = picturesRange->begin + 2;
        const auto bankEnd = picturesRange->end;

        std::map<std::size_t, std::size_t> indexByStart;
        std::map<std::size_t, Arch14TextRef> textPayloads;
        const auto walkProgram = [&](std::size_t start) -> std::size_t {
            if (const auto found = indexByStart.find(start); found != indexByStart.end())
                return found->second;
            const auto index = screens.programs.size();
            indexByStart.emplace(start, index);
            screens.programs.emplace_back();
            auto& program = screens.programs.back();
            std::size_t at = start;
            for (std::size_t step = 0; step < kDecodedItemLimit; ++step) {
                reader.consume(1);
                const auto opAt = at;
                Arch14ScreenInstruction instruction;
                instruction.opcode = static_cast<std::uint8_t>(reader.number(opAt, 1));
                switch (instruction.opcode) {
                case 0:
                    program.instructions.push_back(instruction);
                    return index;
                case 1:
                    for (std::size_t i = 0; i < 4; ++i)
                        instruction.position[i] =
                            static_cast<std::uint8_t>(reader.number(opAt + 1 + i, 1));
                    instruction.color = static_cast<std::uint16_t>(
                        (reader.number(opAt + 5, 1) << 8) | reader.number(opAt + 6, 1));
                    at = opAt + 7;
                    break;
                case 2:
                case 4:
                    instruction.position[0] = static_cast<std::uint8_t>(reader.number(opAt + 1, 1));
                    instruction.position[1] = static_cast<std::uint8_t>(reader.number(opAt + 2, 1));
                    if (instruction.opcode == 2) {
                        const auto address = reader.pointer(opAt + 3);
                        if (address < bankStart || address >= bankEnd)
                            throw std::runtime_error("arch14: picture reference outside the bank");
                        instruction.picture = address - bankStart;
                    } else {
                        instruction.textRef.program = reader.pointer(opAt + 3); // адрес до разрешения
                    }
                    at = opAt + 6;
                    break;
                case 3:
                    for (std::size_t i = 0; i < 6; ++i)
                        instruction.position[i] =
                            static_cast<std::uint8_t>(reader.number(opAt + 1 + i, 1));
                    {
                        const auto address = reader.pointer(opAt + 7);
                        if (address < bankStart || address >= bankEnd)
                            throw std::runtime_error("arch14: picture reference outside the bank");
                        instruction.picture = address - bankStart;
                    }
                    at = opAt + 10;
                    break;
                case 5: {
                    instruction.position[0] = static_cast<std::uint8_t>(reader.number(opAt + 1, 1));
                    instruction.position[1] = static_cast<std::uint8_t>(reader.number(opAt + 2, 1));
                    std::size_t cursor = opAt + 3;
                    for (;;) {
                        const auto value = static_cast<std::uint8_t>(reader.number(cursor, 1));
                        if (!value) {
                            ++cursor;
                            break;
                        }
                        instruction.text.push_back(value);
                        ++cursor;
                        if (value & 0x80) {
                            instruction.text.push_back(
                                static_cast<std::uint8_t>(reader.number(cursor, 1)));
                            ++cursor;
                        }
                    }
                    textPayloads.emplace(opAt + 3,
                                         Arch14TextRef{index, program.instructions.size()});
                    at = cursor;
                    break;
                }
                case 16:
                    instruction.font = static_cast<std::uint8_t>(reader.number(opAt + 1, 1));
                    at = opAt + 2;
                    break;
                case 17:
                    instruction.action.operand =
                        static_cast<std::uint16_t>(reader.number(opAt + 1, 2));
                    instruction.action.opcode = static_cast<std::uint8_t>(reader.number(opAt + 3, 1));
                    at = opAt + 4;
                    break;
                case 18: {
                    instruction.state = static_cast<std::uint16_t>(reader.number(opAt + 1, 1));
                    const auto cases = reader.number(opAt + 2, 1);
                    std::size_t row = opAt + 3;
                    reader.need(row, 4 * cases);
                    for (std::size_t i = 0; i < cases; ++i) {
                        instruction.cases.push_back(
                            {static_cast<std::uint16_t>(reader.number(row, 1)),
                             reader.pointer(row + 1)});
                        row += 4;
                    }
                    const auto ranges = reader.number(row, 1);
                    ++row;
                    reader.need(row, 5 * ranges);
                    for (std::size_t i = 0; i < ranges; ++i) {
                        instruction.ranges.push_back(
                            {static_cast<std::uint16_t>(reader.number(row, 1)),
                             static_cast<std::uint16_t>(reader.number(row + 1, 1)),
                             reader.pointer(row + 2)});
                        row += 5;
                    }
                    reader.consume(cases + ranges);
                    at = row;
                    break;
                }
                case 19: {
                    // Состояние всегда один байт: у opcode 19 шире только счётчики и значения.
                    instruction.state = static_cast<std::uint16_t>(reader.number(opAt + 1, 1));
                    const auto cases = reader.number(opAt + 2, 2);
                    std::size_t row = opAt + 4;
                    reader.need(row, 5 * cases);
                    for (std::size_t i = 0; i < cases; ++i) {
                        instruction.cases.push_back(
                            {static_cast<std::uint16_t>(reader.number(row, 2)),
                             reader.pointer(row + 2)});
                        row += 5;
                    }
                    const auto ranges = reader.number(row, 2);
                    row += 2;
                    reader.need(row, 7 * ranges);
                    for (std::size_t i = 0; i < ranges; ++i) {
                        instruction.ranges.push_back(
                            {static_cast<std::uint16_t>(reader.number(row, 2)),
                             static_cast<std::uint16_t>(reader.number(row + 2, 2)),
                             reader.pointer(row + 4)});
                        row += 7;
                    }
                    reader.consume(cases + ranges);
                    at = row;
                    break;
                }
                case 20:
                    instruction.program = reader.pointer(opAt + 1); // адрес до разрешения
                    program.instructions.push_back(instruction);
                    return index;
                default:
                    throw std::runtime_error("arch14: unsupported screen opcode " +
                                             std::to_string(instruction.opcode));
                }
                program.instructions.push_back(std::move(instruction));
            }
            throw std::runtime_error("arch14: screen program has no terminator");
        };

        std::vector<std::size_t> queue;
        std::vector<bool> enqueued;
        const auto enqueue = [&](std::size_t index) {
            if (enqueued.size() <= index) enqueued.resize(index + 1, false);
            if (!enqueued[index]) {
                enqueued[index] = true;
                queue.push_back(index);
            }
        };
        for (auto& mode : screens.modes)
            for (auto& page : mode.pages) enqueue(walkProgram(page.program));
        for (const auto address : tableAddresses) enqueue(walkProgram(address));
        for (std::size_t qi = 0; qi < queue.size(); ++qi) {
            std::vector<std::size_t> targets;
            for (const auto& instruction : screens.programs[queue[qi]].instructions) {
                if (instruction.opcode == 18 || instruction.opcode == 19) {
                    for (const auto& branch : instruction.cases) targets.push_back(branch.program);
                    for (const auto& branch : instruction.ranges) targets.push_back(branch.program);
                } else if (instruction.opcode == 20) {
                    targets.push_back(instruction.program);
                }
            }
            for (const auto address : targets) enqueue(walkProgram(address));
        }

        for (auto& mode : screens.modes) {
            for (auto& page : mode.pages) {
                const auto found = indexByStart.find(page.program);
                if (found == indexByStart.end())
                    throw std::runtime_error("arch14: unresolved page program");
                page.program = found->second;
            }
        }
        for (const auto address : tableAddresses) {
            const auto found = indexByStart.find(address);
            if (found == indexByStart.end())
                throw std::runtime_error("arch14: unresolved screen table program");
            screens.table.push_back(found->second);
        }

        for (auto& program : screens.programs) {
            for (auto& instruction : program.instructions) {
                if (instruction.opcode == 4) {
                    const auto found = textPayloads.find(instruction.textRef.program);
                    if (found == textPayloads.end())
                        throw std::runtime_error("arch14: text reference does not name an inline string");
                    instruction.textRef = found->second;
                } else if (instruction.opcode == 18 || instruction.opcode == 19) {
                    for (auto& branch : instruction.cases) {
                        const auto found = indexByStart.find(branch.program);
                        if (found == indexByStart.end())
                            throw std::runtime_error("arch14: unresolved switch case");
                        branch.program = found->second;
                    }
                    for (auto& branch : instruction.ranges) {
                        const auto found = indexByStart.find(branch.program);
                        if (found == indexByStart.end())
                            throw std::runtime_error("arch14: unresolved switch range");
                        branch.program = found->second;
                    }
                } else if (instruction.opcode == 20) {
                    const auto found = indexByStart.find(instruction.program);
                    if (found == indexByStart.end())
                        throw std::runtime_error("arch14: unresolved screen jump");
                    instruction.program = found->second;
                }
            }
        }
        return screens;
    } catch (const std::runtime_error& error) {
        return makeError(ErrorCode::Format, error.what());
    }
}

Result<std::vector<Arch14Block>> buildArch14Screens(const std::string& name, const Arch14Screens& screens) {
    if (name.empty() || screens.modes.size() > 0xffffff || screens.table.size() > 65535)
        return makeError(ErrorCode::Format, "arch14: invalid screen table name or count");
    if (screens.pictures.size() < 2)
        return makeError(ErrorCode::Format, "arch14: picture bank has no prefix");
    const auto programCount = screens.programs.size();
    const auto programName = [&](std::size_t index) { return name + ":program:" + std::to_string(index); };
    const auto modeName = [&](std::size_t index) { return name + ":mode:" + std::to_string(index); };
    const auto listsName = name + ":lists";
    const auto picturesName = name + ":pictures";

    // Пул программ читается в порядке обнаружения: корни, затем ветви переключателей.
    std::vector<bool> seen(programCount, false);
    std::vector<std::size_t> queue;
    std::size_t next = 0;
    const auto discover = [&](std::size_t index) -> const char* {
        if (index >= programCount) return "arch14: program index out of range";
        if (!seen[index]) {
            if (index != next) return "arch14: program pool is not in discovery order";
            seen[index] = true;
            ++next;
            queue.push_back(index);
        }
        return nullptr;
    };
    for (const auto& mode : screens.modes)
        for (const auto& page : mode.pages)
            if (const auto error = discover(page.program))
                return makeError(ErrorCode::Format, error);
    for (const auto index : screens.table)
        if (const auto error = discover(index)) return makeError(ErrorCode::Format, error);
    for (std::size_t qi = 0; qi < queue.size(); ++qi) {
        for (const auto& instruction : screens.programs[queue[qi]].instructions) {
            if (instruction.opcode == 18 || instruction.opcode == 19) {
                for (const auto& branch : instruction.cases)
                    if (const auto error = discover(branch.program))
                        return makeError(ErrorCode::Format, error);
                for (const auto& branch : instruction.ranges)
                    if (const auto error = discover(branch.program))
                        return makeError(ErrorCode::Format, error);
            } else if (instruction.opcode == 20) {
                if (const auto error = discover(instruction.program))
                    return makeError(ErrorCode::Format, error);
            }
        }
    }
    if (next != programCount)
        return makeError(ErrorCode::Format, "arch14: unreachable screen program");
    for (std::size_t i = 0; i < programCount; ++i) {
        const auto& program = screens.programs[i];
        if (program.instructions.empty())
            return makeError(ErrorCode::Format, "arch14: empty screen program");
        const auto last = program.instructions.back().opcode;
        if (last != 0 && last != 20)
            return makeError(ErrorCode::Format, "arch14: screen program has no terminator");
        for (std::size_t j = 0; j < program.instructions.size(); ++j) {
            const auto& instruction = program.instructions[j];
            if ((instruction.opcode == 0 || instruction.opcode == 20) &&
                j + 1 != program.instructions.size())
                return makeError(ErrorCode::Format, "arch14: screen program continues past its terminator");
            if (instruction.opcode == 4) {
                if (instruction.textRef.program >= programCount ||
                    instruction.textRef.instruction >=
                        screens.programs[instruction.textRef.program].instructions.size())
                    return makeError(ErrorCode::Format, "arch14: text reference is out of range");
                if (screens.programs[instruction.textRef.program]
                        .instructions[instruction.textRef.instruction]
                        .opcode != 5)
                    return makeError(ErrorCode::Format,
                                     "arch14: text reference does not name an inline string");
            }
            if ((instruction.opcode == 2 || instruction.opcode == 3) &&
                instruction.picture >= screens.pictures.size() - 2)
                return makeError(ErrorCode::Format, "arch14: picture reference outside the bank");
        }
    }

    std::vector<std::vector<std::size_t>> offsets(programCount);
    std::vector<std::size_t> sizes(programCount, 0);
    for (std::size_t i = 0; i < programCount; ++i) {
        std::size_t at = 0;
        for (const auto& instruction : screens.programs[i].instructions) {
            const auto size = screenInstructionSize(instruction);
            if (!size) return std::unexpected(size.error());
            offsets[i].push_back(at);
            at += *size;
        }
        sizes[i] = at;
    }

    Arch14Block lists{.name = listsName, .bytes = {}, .fixups = {}};
    if (screens.startup.size() > 255)
        return makeError(ErrorCode::Format, "arch14: startup list exceeds one byte of entries");
    lists.bytes.push_back(static_cast<std::uint8_t>(screens.startup.size()));
    for (const auto& atom : screens.startup) {
        lists.bytes.push_back(static_cast<std::uint8_t>(atom.operand));
        lists.bytes.push_back(static_cast<std::uint8_t>(atom.operand >> 8));
        lists.bytes.push_back(atom.opcode);
    }
    std::vector<std::vector<std::size_t>> pageListOffsets(screens.modes.size());
    for (std::size_t i = 0; i < screens.modes.size(); ++i) {
        pageListOffsets[i].resize(screens.modes[i].pages.size());
        for (std::size_t j = 0; j < screens.modes[i].pages.size(); ++j) {
            const auto encoded = encodeTaggedList(screens.modes[i].pages[j].list);
            if (!encoded) return std::unexpected(encoded.error());
            pageListOffsets[i][j] = lists.bytes.size();
            lists.bytes.insert(lists.bytes.end(), encoded->begin(), encoded->end());
        }
    }

    Arch14Block modesTable{.name = name + ":modes",
                           .bytes = Bytes(3 + 3 * screens.modes.size(), 0), .fixups = {}};
    put(modesTable.bytes, 0, static_cast<std::uint32_t>(screens.modes.size()), 3);
    std::vector<Arch14Block> modeBlocks;
    for (std::size_t i = 0; i < screens.modes.size(); ++i) {
        const auto& mode = screens.modes[i];
        if (mode.pages.size() > 65535)
            return makeError(ErrorCode::Format, "arch14: too many pages in a mode");
        const auto modeList = encodeTaggedList(mode.list);
        if (!modeList) return std::unexpected(modeList.error());
        const auto listSize = modeList->size();
        const auto discriminator = listSize + 6 * mode.pages.size();
        Arch14Block block{.name = modeName(i),
                          .bytes = Bytes(discriminator + 6 + 3 * mode.pages.size(), 0), .fixups = {}};
        std::copy(modeList->begin(), modeList->end(), block.bytes.begin());
        for (std::size_t j = 0; j < mode.pages.size(); ++j) {
            const auto record = listSize + 6 * j;
            block.fixups.push_back({record, {listsName, pageListOffsets[i][j]}});
            block.fixups.push_back({record + 3, {programName(mode.pages[j].program), 0}});
        }
        block.bytes[discriminator] = mode.kind;
        block.fixups.push_back({discriminator + 1, {block.name, 0}});
        put(block.bytes, discriminator + 4, static_cast<std::uint32_t>(mode.pages.size()), 2);
        for (std::size_t j = 0; j < mode.pages.size(); ++j)
            block.fixups.push_back({discriminator + 6 + 3 * j, {block.name, listSize + 6 * j}});
        modesTable.fixups.push_back({3 + 3 * i, {block.name, discriminator}});
        modeBlocks.push_back(std::move(block));
    }

    Arch14Block programsTable{.name = name + ":programs",
                              .bytes = Bytes(2 + 3 * screens.table.size(), 0), .fixups = {}};
    put(programsTable.bytes, 0, static_cast<std::uint32_t>(screens.table.size()), 2);
    for (std::size_t i = 0; i < screens.table.size(); ++i)
        programsTable.fixups.push_back({2 + 3 * i, {programName(screens.table[i]), 0}});

    std::vector<Arch14Block> programBlocks;
    for (std::size_t i = 0; i < programCount; ++i) {
        Arch14Block block{.name = programName(i), .bytes = Bytes(sizes[i], 0), .fixups = {}};
        for (std::size_t j = 0; j < screens.programs[i].instructions.size(); ++j) {
            const auto& instruction = screens.programs[i].instructions[j];
            const auto at = offsets[i][j];
            block.bytes[at] = instruction.opcode;
            switch (instruction.opcode) {
            case 0:
                break;
            case 1:
                for (std::size_t k = 0; k < 4; ++k) block.bytes[at + 1 + k] = instruction.position[k];
                block.bytes[at + 5] = static_cast<std::uint8_t>(instruction.color >> 8);
                block.bytes[at + 6] = static_cast<std::uint8_t>(instruction.color);
                break;
            case 2:
                block.bytes[at + 1] = instruction.position[0];
                block.bytes[at + 2] = instruction.position[1];
                block.fixups.push_back({at + 3, {picturesName, 2 + instruction.picture}});
                break;
            case 3:
                for (std::size_t k = 0; k < 6; ++k) block.bytes[at + 1 + k] = instruction.position[k];
                block.fixups.push_back({at + 7, {picturesName, 2 + instruction.picture}});
                break;
            case 4:
                block.bytes[at + 1] = instruction.position[0];
                block.bytes[at + 2] = instruction.position[1];
                block.fixups.push_back(
                    {at + 3, {programName(instruction.textRef.program),
                              offsets[instruction.textRef.program][instruction.textRef.instruction] + 3}});
                break;
            case 5:
                block.bytes[at + 1] = instruction.position[0];
                block.bytes[at + 2] = instruction.position[1];
                std::copy(instruction.text.begin(), instruction.text.end(),
                          block.bytes.begin() + static_cast<std::ptrdiff_t>(at + 3));
                break;
            case 16:
                block.bytes[at + 1] = instruction.font;
                break;
            case 17:
                put(block.bytes, at + 1, instruction.action.operand, 2);
                block.bytes[at + 3] = instruction.action.opcode;
                break;
            case 18: {
                block.bytes[at + 1] = static_cast<std::uint8_t>(instruction.state);
                block.bytes[at + 2] = static_cast<std::uint8_t>(instruction.cases.size());
                std::size_t row = at + 3;
                for (const auto& branch : instruction.cases) {
                    block.bytes[row] = static_cast<std::uint8_t>(branch.value);
                    block.fixups.push_back({row + 1, {programName(branch.program), 0}});
                    row += 4;
                }
                block.bytes[row] = static_cast<std::uint8_t>(instruction.ranges.size());
                ++row;
                for (const auto& branch : instruction.ranges) {
                    block.bytes[row] = static_cast<std::uint8_t>(branch.low);
                    block.bytes[row + 1] = static_cast<std::uint8_t>(branch.high);
                    block.fixups.push_back({row + 2, {programName(branch.program), 0}});
                    row += 5;
                }
                break;
            }
            case 19: {
                block.bytes[at + 1] = static_cast<std::uint8_t>(instruction.state);
                put(block.bytes, at + 2, static_cast<std::uint32_t>(instruction.cases.size()), 2);
                std::size_t row = at + 4;
                for (const auto& branch : instruction.cases) {
                    put(block.bytes, row, branch.value, 2);
                    block.fixups.push_back({row + 2, {programName(branch.program), 0}});
                    row += 5;
                }
                put(block.bytes, row, static_cast<std::uint32_t>(instruction.ranges.size()), 2);
                row += 2;
                for (const auto& branch : instruction.ranges) {
                    put(block.bytes, row, branch.low, 2);
                    put(block.bytes, row + 2, branch.high, 2);
                    block.fixups.push_back({row + 4, {programName(branch.program), 0}});
                    row += 7;
                }
                break;
            }
            case 20:
                block.fixups.push_back({at + 1, {programName(instruction.program), 0}});
                break;
            default:
                return makeError(ErrorCode::Format, "arch14: unsupported screen opcode");
            }
        }
        programBlocks.push_back(std::move(block));
    }

    Arch14Block pictures{.name = picturesName, .bytes = screens.pictures, .fixups = {},
                         .keepInWindow = false};
    std::vector<Arch14Block> blocks;
    blocks.push_back(std::move(modesTable));
    for (auto& block : modeBlocks) blocks.push_back(std::move(block));
    blocks.push_back(std::move(lists));
    blocks.push_back(std::move(programsTable));
    for (auto& block : programBlocks) blocks.push_back(std::move(block));
    blocks.push_back(std::move(pictures));
    return blocks;
}
} // namespace harmony::formats
