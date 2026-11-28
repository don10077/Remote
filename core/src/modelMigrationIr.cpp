/**
 * @file modelMigrationIr.cpp
 * @brief X2: решения переноса команд 900 → 1100 (копия общего повтора, бит переключения).
 */

#include "harmony/core/modelMigrationIr.h"

#include <algorithm>
#include <cstdint>

namespace harmony {

std::string MigratedCommand::warning() const {
    return warnings.empty() ? std::string() : warnings.front();
}

namespace {

/// Делает общий повтор локальным, сохраняя все варианты и параметры записи.
formats::SsirSequence ownSequence(formats::SsirSequence sequence) {
    for (auto& variant : sequence.variants) {
        if (variant.sharedRepeat.empty()) continue;
        variant.repeatAt = variant.words.size();
        variant.words.insert(variant.words.end(), variant.sharedRepeat.begin(),
                             variant.sharedRepeat.end());
        variant.sharedRepeat.clear();
    }
    return sequence;
}

/// Сегмент 1100: задержка перед первым импульсом, сигнал и признак конца.
formats::SsirVariant segment(std::span<const std::uint16_t> words, int preSilenceMs) {
    formats::SsirVariant variant;
    for (std::int64_t silence = std::int64_t{preSilenceMs} * 1000; silence > 0;) {
        const auto part = std::min<std::int64_t>(silence, 0x7FFF);
        variant.words.push_back(static_cast<std::uint16_t>(part));
        silence -= part;
    }
    variant.words.insert(variant.words.end(), words.begin(), words.end());
    variant.words.insert(variant.words.end(), {0x0001, 0x0000});
    return variant;
}

/// Кодирует один вариант нажатия и удержания, используя известный повтор.
void appendVariants(MigratedCommand& command, const SourceCommand& source,
                    const ir::IrSignal& signal, bool useRepeat) {
    const auto encoded = formats::variantFromSignal(signal);
    const std::span<const std::uint16_t> words(encoded.words);
    if (words.empty()) return;

    auto frame = words;
    std::span<const std::uint16_t> repeat;
    if (useRepeat) {
        if (!source.sharedRepeatWords.empty()) {
            repeat = source.sharedRepeatWords;
        } else if (source.repeatAt && *source.repeatAt > 0 && *source.repeatAt < words.size()) {
            frame = words.first(*source.repeatAt);
            repeat = words.subspan(*source.repeatAt);
        }
    }
    command.sequence.variants.push_back(segment(frame, source.pressPreSilenceMs));
    auto hold = segment(frame, source.holdPreSilenceMs);
    if (!repeat.empty()) {
        hold.repeatAt = hold.words.size();
        hold.words.insert(hold.words.end(), repeat.begin(), repeat.end());
        if (repeat.size() < 2 || repeat[repeat.size() - 2] != 0x0001 || repeat.back() != 0) {
            hold.words.insert(hold.words.end(), {0x0001, 0x0000});
        }
    }
    command.holdSequence.variants.push_back(std::move(hold));
}

} // namespace

std::vector<MigratedCommand> mapIrCommands(std::span<const SourceCommand> commands) {
    std::vector<MigratedCommand> out;
    out.reserve(commands.size());

    for (const auto& cmd : commands) {
        MigratedCommand item;
        item.name = cmd.name;
        if (cmd.nativePress) {
            item.sequence = ownSequence(*cmd.nativePress);
            if (cmd.nativeHold) item.holdSequence = ownSequence(*cmd.nativeHold);
            out.push_back(std::move(item));
            continue;
        }
        if (cmd.signal.durations.empty()) {
            if (!cmd.sharedRepeatWords.empty()) {
                item.warnings.push_back("cannot make the own copy: the reader named no press "
                                        "frame for command “" + cmd.name + "”");
            }
            out.push_back(std::move(item));
            continue;
        }

        item.sequence = formats::sequenceFromSignal(cmd.signal);
        item.sequence.variants.clear();
        item.holdSequence = item.sequence;
        appendVariants(item, cmd, cmd.signal, true);

        if (cmd.toggleVariant) {
            appendVariants(item, cmd, *cmd.toggleVariant, false);
        } else if (!cmd.protocol && cmd.sharedRepeatWords.empty()) {
            item.warnings.push_back("signal carried as recorded frame: cannot know whether "
                                    "the protocol changes a bit, behaviour may differ");
        }
        out.push_back(std::move(item));
    }
    return out;
}

void remapCommandReferences(std::span<MigratedCommand> commands, int targetDevice,
                            int firstSequence) {
    int nextPress = firstSequence;
    int nextHold = firstSequence + static_cast<int>(std::ranges::count_if(
        commands, [](const MigratedCommand& command) { return !command.sequence.variants.empty(); }));
    for (MigratedCommand& command : commands) {
        if (command.sequence.variants.empty()) {
            command.press.reset();
            command.hold.reset();
            continue;
        }
        command.press = model::SequenceRef{targetDevice, nextPress++};
        command.hold.reset();
        if (!command.holdSequence.variants.empty()) {
            command.hold = model::SequenceRef{targetDevice, nextHold++};
        }
    }
}

} // namespace harmony
