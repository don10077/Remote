/**
 * @file modelMigrationIr.cpp
 * @brief X2: решения переноса команд 900 → 1100 (копия общего повтора, бит переключения).
 */

#include "harmony/core/modelMigrationIr.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include "harmony/core/ir/carrierVm.h"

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

/// Наименьшая часть, которая повторяется в сигнале целиком (кадр, повторённый N раз).
///
/// Так устроен сгенерированный по протоколу сигнал, у которого повтор — тот же кадр
/// (Denon/Kaseikyo): читатель не назвал точку повтора, но кадр внутри сигнала виден.
/// Возвращает весь сигнал, если он не делится на одинаковые части.
std::span<const std::uint16_t> repeatUnit(std::span<const std::uint16_t> words) {
    for (std::size_t part = 2; part <= words.size() / 2; ++part) {
        if (words.size() % part != 0) continue;
        if (std::equal(words.begin() + part, words.end(), words.begin())) {
            return words.first(part);
        }
    }
    return words;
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
    // У 1100 точка повтора есть у каждой холд-последовательности (замер по родному
    // файлу: 228 из 228), а у нажатия — ни у одной. Без неё прошивка молчит на кнопке
    // `_Hold`. Когда читатель точку не назвал, повторяем кадр сами.
    auto repeated = repeat;
    if (repeated.empty()) repeated = repeatUnit(frame);
    if (!repeated.empty()) {
        hold.repeatAt = hold.words.size();
        hold.words.insert(hold.words.end(), repeated.begin(), repeated.end());
        if (repeated.size() < 2 || repeated[repeated.size() - 2] != 0x0001 || repeated.back() != 0) {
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

namespace {

/// Нормализует все сегменты записи, не отбрасывая повторы или второй кадр команды.
Result<std::vector<int>> waveform(std::span<const std::uint16_t> words) {
    std::vector<int> out;
    if (words.size() < 2 || words[words.size() - 2] != 1 || words.back() != 0)
        return makeError(ErrorCode::Format, "the sequence has no end marker");
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i] == 1 && i + 1 < words.size() && words[i + 1] == 0) {
            ++i;
            continue;
        }
        const int length = words[i] & 0x7FFF;
        if (!length) return makeError(ErrorCode::Format, "the sequence has an empty waveform word");
        const int duration = words[i] & 0x8000 ? length : -length;
        if (out.empty() && duration < 0) continue;
        if (!out.empty() && (out.back() > 0) == (duration > 0)) out.back() += duration;
        else out.push_back(duration);
    }
    if (out.empty()) return makeError(ErrorCode::Format, "the command produces an empty IR signal");
    return out;
}

/// Сравнивает длительности, сохраняя число импульсов и пауз, включая конечную паузу.
bool sameWaveform(const std::vector<int>& expected, const std::vector<int>& actual) {
    if (expected.size() != actual.size()) return false;
    for (std::size_t i = 0; i < expected.size(); ++i) {
        if ((expected[i] > 0) != (actual[i] > 0)) return false;
        // Допускается только округление таймингов записи и номинального протокола.
        if (std::abs(expected[i] - actual[i]) > std::max(20, std::abs(expected[i]) / 50))
            return false;
    }
    return true;
}

/// Начальная пауза записи; её должны воспроизводить параметры устройства и кода.
std::int64_t leadSilence(std::span<const std::uint16_t> words) {
    std::int64_t total = 0;
    for (const auto word : words) {
        if (word & 0x8000) break;
        total += word;
    }
    return total;
}

/// Запись удержания с ещё одним циклом повтора (локальным или общим).
Result<std::vector<int>> heldWaveform(const formats::SsirVariant& variant, unsigned extra) {
    auto words = variant.words;
    std::span<const std::uint16_t> repeat;
    if (!variant.sharedRepeat.empty()) repeat = variant.sharedRepeat;
    else if (variant.repeatAt && *variant.repeatAt < words.size())
        repeat = std::span(variant.words).subspan(*variant.repeatAt);
    else return makeError(ErrorCode::Unsupported, "the hold sequence has no known repeat segment");
    // Общая ссылка не включает первый цикл в words, локальная уже включает его.
    const unsigned count = extra + (variant.sharedRepeat.empty() ? 0U : 1U);
    for (unsigned i = 0; i < count; ++i) words.insert(words.end(), repeat.begin(), repeat.end());
    return waveform(words);
}

} // namespace

Result<ir::NativeCommand> protocolFromSequences(const SourceCommand& command) {
    if (!command.nativePress || !command.nativeHold)
        return makeError(ErrorCode::Unsupported, "separate press and hold recordings are required");
    const auto& press = *command.nativePress;
    const auto& hold = *command.nativeHold;
    if (press.variants.empty() || press.variants.size() > 2 ||
        press.variants.size() != hold.variants.size())
        return makeError(ErrorCode::Unsupported, "the sequence variants cannot be represented by one toggle bit");
    if (!press.carrierPeriodNs || hold.carrierPeriodNs != press.carrierPeriodNs ||
        std::abs(static_cast<long long>(press.carrierOnNs) * 2 - press.carrierPeriodNs) > 1 ||
        hold.carrierOnNs != press.carrierOnNs)
        return makeError(ErrorCode::Unsupported, "the recorded carrier cannot be preserved by the protocol writer");
    const auto signal = formats::firstFrameSignal(press);
    const auto decoded = signal ? ir::nativeProtocolOf(*signal) : std::nullopt;
    if (!decoded) return makeError(ErrorCode::Unsupported, "the recorded command has no known native protocol");
    auto candidate = ir::nativeCommand(decoded->protocol, decoded->address, decoded->command);
    if (!candidate) return candidate;
    for (const auto& variant : press.variants) {
        if (variant.repeatAt || !variant.sharedRepeat.empty())
            return makeError(ErrorCode::Unsupported, "the press recording has a repeat pointer");
        if (leadSilence(variant.words) != std::int64_t{command.pressPreSilenceMs} * 1000)
            return makeError(ErrorCode::Unsupported, "the recorded press delay differs from the device timing");
    }
    for (const auto& variant : hold.variants) {
        if (leadSilence(variant.words) != std::int64_t{command.holdPreSilenceMs} * 1000)
            return makeError(ErrorCode::Unsupported, "the recorded hold delay differs from the device timing");
    }
    // Не угадываем число обязательных повторов по одному распознанному кадру.
    // Подбираем только представление, совпавшее со всеми сохранёнными фазами.
    for (unsigned minimum = 0; minimum <= 16; ++minimum) {
        candidate->code[4] = static_cast<std::uint8_t>(minimum);
        bool matches = true;
        for (unsigned toggle = 0; toggle < 2 && matches; ++toggle) {
            const auto variant = toggle % press.variants.size();
            const auto recordedPress = waveform(press.variants[variant].words);
            const auto recordedHold = heldWaveform(hold.variants[variant], 0);
            const auto recordedLongHold = heldWaveform(hold.variants[variant], 1);
            const auto tap = ir::runCarrier(candidate->protocol, candidate->code, toggle, 0);
            if (!recordedPress || !tap ||
                std::abs(static_cast<long long>(tap->signal.frequency) - press.frequency()) >
                    press.frequency() / 100 ||
                !sameWaveform(*recordedPress, tap->signal.durations)) {
                matches = false;
                break;
            }
            const auto held = ir::runCarrier(candidate->protocol, candidate->code, toggle, std::max(1U, minimum));
            const auto longHeld = ir::runCarrier(candidate->protocol, candidate->code, toggle, std::max(1U, minimum) + 1);
            matches = recordedPress && recordedHold && recordedLongHold && tap && held && longHeld &&
                sameWaveform(*recordedPress, tap->signal.durations) &&
                sameWaveform(*recordedHold, held->signal.durations) &&
                sameWaveform(*recordedLongHold, longHeld->signal.durations);
        }
        if (matches) {
            candidate->code[2] = static_cast<std::uint8_t>(command.pressPreSilenceMs);
            candidate->code[3] = static_cast<std::uint8_t>(command.pressPreSilenceMs >> 8);
            return candidate;
        }
    }
    return makeError(ErrorCode::Unsupported,
        "the native protocol changes the press, hold or toggle waveform of the recording");
}

void remapCommandReferences(std::span<MigratedCommand> commands, int targetDevice,
                            int firstSequence) {
    // Чередование press/hold на каждую команду (press=2i, hold=2i+1), а не родной
    // порядок «сначала все нажатия, затем удержания»: прошивка 1100 молчит на
    // последовательностях с большим локальным номером (замер на ресивере: 144 играет,
    // 205 молчит), и на устройстве с 215 командами все hold при родном порядке
    // ложились на 215+ — громкость молчала на удержании. Чередование держит удержания
    // первых команд в рабочей зоне; какие команды первыми — решает порядок в документе.
    int next = firstSequence;
    for (MigratedCommand& command : commands) {
        if (command.sequence.variants.empty()) {
            command.press.reset();
            command.hold.reset();
            continue;
        }
        command.press = model::SequenceRef{targetDevice, next++};
        command.hold.reset();
        if (!command.holdSequence.variants.empty()) {
            command.hold = model::SequenceRef{targetDevice, next++};
        }
    }
}

} // namespace harmony
