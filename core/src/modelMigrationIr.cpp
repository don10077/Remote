/**
 * @file modelMigrationIr.cpp
 * @brief X2: решения переноса команд 900 → 1100 (копия общего повтора, бит переключения).
 */

#include "harmony/core/modelMigrationIr.h"

namespace harmony {

std::string MigratedCommand::warning() const {
    return warnings.empty() ? std::string() : warnings.front();
}

std::vector<MigratedCommand> mapIrCommands(std::span<const SourceCommand> commands) {
    std::vector<MigratedCommand> out;
    out.reserve(commands.size());

    for (const auto& cmd : commands) {
        MigratedCommand item;
        item.name = cmd.name;

        if (!cmd.sharedRepeatWords.empty()) {
            // Решение 1 (владелец 26.11, уточнено 27.11): ссылки в формате цели нет —
            // слова читателя становятся собственным вариантом. Пара `0x0001 0x0000`,
            // которая закрывает кадр нажатия, сохраняется; точка повтора — первое слово
            // после неё, так её ставит файл (фикстура `deviceSequenceTest`).
            if (cmd.signal.durations.empty()) {
                item.warnings.push_back("cannot make the own copy: the reader named no press "
                                        "frame for command “" + cmd.name + "”");
                out.push_back(std::move(item));
                continue;
            }
            item.sequence = formats::sequenceFromSignal(cmd.signal);
            auto& copy = item.sequence.variants.front();
            copy.words.push_back(0x0001);
            copy.words.push_back(0x0000);
            copy.words.insert(copy.words.end(), cmd.sharedRepeatWords.begin(),
                              cmd.sharedRepeatWords.end());
            copy.repeatAt = copy.words.size() - cmd.sharedRepeatWords.size();
            out.push_back(std::move(item));
            continue;
        }

        if (cmd.signal.durations.empty()) {
            out.push_back(std::move(item));
            continue;
        }

        item.sequence = formats::sequenceFromSignal(cmd.signal);
        if (cmd.repeatAt) {
            // Решение 2: точка повтора — только из данных протокола.
            item.sequence.variants.front().repeatAt = cmd.repeatAt;
        }

        if (cmd.toggleVariant) {
            item.sequence.variants.push_back(formats::variantFromSignal(*cmd.toggleVariant));
        } else if (!cmd.protocol) {
            // Решение 2 (владелец 26.11): неоткуда взять бит — переносим как есть и говорим.
            item.warnings.push_back("signal carried as recorded frame: cannot know whether "
                                    "the protocol changes a bit, behaviour may differ");
        }
        out.push_back(std::move(item));
    }
    return out;
}

void remapCommandReferences(std::span<MigratedCommand> commands, int targetDevice,
                            int firstSequence) {
    int next = firstSequence;
    for (MigratedCommand& command : commands) {
        if (command.sequence.variants.empty()) {
            command.press.reset();
            command.hold.reset();
            continue;
        }
        const model::SequenceRef reference{targetDevice, next};
        command.press = reference;
        command.hold = reference;
        ++next;
    }
}

} // namespace harmony
