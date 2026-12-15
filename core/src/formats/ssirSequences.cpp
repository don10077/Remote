/**
 * @file ssirSequences.cpp
 * @brief Разбор SsIr.bin пульта Harmony 1100 (последовательности устройств).
 */

#include "harmony/core/formats/ssirSequences.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <set>

namespace harmony::formats {

namespace {

constexpr std::size_t kMaxWords = 1 << 16; ///< Сигнал длиннее не бывает: хватило бы и 4096
constexpr std::int32_t kMaxWordDuration = 32767; ///< Слово u16: бит 15 — импульс

void put16(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
}

void put24(Bytes& out, std::uint32_t value) {
    put16(out, value & 0xFFFF);
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
}

void put8(Bytes& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

std::uint32_t u16(std::span<const std::uint8_t> d, std::size_t at) {
    return static_cast<std::uint32_t>(d[at]) | (static_cast<std::uint32_t>(d[at + 1]) << 8);
}

std::uint32_t u24(std::span<const std::uint8_t> d, std::size_t at) {
    return u16(d, at) | (static_cast<std::uint32_t>(d[at + 2]) << 16);
}

std::unexpected<Error> bad(const char* text) {
    return makeError(ErrorCode::Format, text);
}

/// Читатель с проверкой границ: любая попытка выйти за файл — ошибка, а не чтение мусора.
struct Reader {
    std::span<const std::uint8_t> data;

    bool has(std::size_t at, std::size_t count) const {
        return at <= data.size() && count <= data.size() - at;
    }
};

struct VariantRef {
    std::size_t waveform;
    std::size_t repeat; ///< 0 — нет
};

struct SequenceRef {
    std::size_t carrier;
    std::vector<VariantRef> variants;
};

} // namespace

std::uint32_t SsirSequence::frequency() const {
    if (carrierPeriodNs == 0) {
        return 0;
    }
    // Округление к ближайшему: период 26316 нс — это 38 кГц, а не 37999.
    const std::uint64_t roundNs = 1'000'000'000ull + carrierPeriodNs / 2;
    return static_cast<std::uint32_t>(roundNs / carrierPeriodNs);
}

std::size_t SsirSequences::sequenceCount() const {
    std::size_t total = 0;
    for (const auto& device : devices) {
        total += device.size();
    }
    return total;
}

Result<SsirSequences> parseSsirSequences(std::span<const std::uint8_t> file) {
    const Reader in{file};
    if (!in.has(0, 5) || u16(file, 0) != 1) {
        return bad("SsIr.bin: unsupported layout (not a Harmony 1100 sequence table)");
    }
    const std::size_t root = u24(file, 2);
    if (!in.has(root, 1)) {
        return bad("SsIr.bin: the root directory is outside the file");
    }

    // Первый проход: собрать все структуры и ссылки; каждая граница проверяется.
    std::set<std::size_t> starts{root};
    std::vector<std::vector<SequenceRef>> refs;

    const std::size_t deviceCount = file[root];
    if (!in.has(root + 1, 3 * deviceCount)) {
        return bad("SsIr.bin: the device directory is cut off");
    }
    for (std::size_t device = 0; device < deviceCount; ++device) {
        const std::size_t table = u24(file, root + 1 + 3 * device);
        if (!in.has(table, 3)) {
            return bad("SsIr.bin: a device table is outside the file");
        }
        starts.insert(table);
        const std::size_t count = u16(file, table + 1);
        if (!in.has(table + 3, 3 * count)) {
            return bad("SsIr.bin: a sequence list is cut off");
        }
        auto& list = refs.emplace_back();
        for (std::size_t s = 0; s < count; ++s) {
            const std::size_t record = u24(file, table + 3 + 3 * s);
            if (!in.has(record, 1)) {
                return bad("SsIr.bin: a sequence record is outside the file");
            }
            starts.insert(record);
            SequenceRef ref{};
            const std::size_t carriers = file[record];
            if (carriers == 0 || !in.has(record + 1, 3 * carriers + 1)) {
                return bad("SsIr.bin: a sequence record is cut off");
            }
            ref.carrier = u24(file, record + 1);
            if (!in.has(ref.carrier, 7)) {
                return bad("SsIr.bin: a carrier descriptor is outside the file");
            }
            starts.insert(ref.carrier);
            const std::size_t variantsAt = record + 1 + 3 * carriers;
            const std::size_t variants = file[variantsAt];
            if (!in.has(variantsAt + 1, 9 * variants)) {
                return bad("SsIr.bin: the variants of a sequence are cut off");
            }
            for (std::size_t v = 0; v < variants; ++v) {
                const std::size_t at = variantsAt + 1 + 9 * v;
                VariantRef variant{u24(file, at), u24(file, at + 3)};
                if (!in.has(variant.waveform, 2)) {
                    return bad("SsIr.bin: a waveform is outside the file");
                }
                if (variant.repeat != 0 && !in.has(variant.repeat, 2)) {
                    return bad("SsIr.bin: a repeat point is outside the file");
                }
                starts.insert(variant.waveform);
                ref.variants.push_back(variant);
            }
            list.push_back(std::move(ref));
        }
    }

    // Конец сигнала — ближайшая следующая структура пула либо конец файла; слова целые.
    const auto endOf = [&](std::size_t offset) {
        const auto next = starts.upper_bound(offset);
        std::size_t end = next == starts.end() ? file.size() : *next;
        end = offset + ((end - offset) & ~std::size_t{1});
        return end;
    };
    const auto wordsFrom = [&](std::size_t from, std::size_t to) {
        std::vector<std::uint16_t> words;
        for (std::size_t at = from; at + 2 <= to && words.size() < kMaxWords; at += 2) {
            words.push_back(static_cast<std::uint16_t>(u16(file, at)));
        }
        return words;
    };

    SsirSequences result;
    for (const auto& device : refs) {
        auto& out = result.devices.emplace_back();
        for (const auto& ref : device) {
            SsirSequence sequence;
            sequence.carrierPeriodNs = u24(file, ref.carrier + 1);
            sequence.carrierOnNs = u24(file, ref.carrier + 4);
            for (const auto& variant : ref.variants) {
                SsirVariant item;
                const std::size_t end = endOf(variant.waveform);
                item.words = wordsFrom(variant.waveform, end);
                if (variant.repeat != 0) {
                    if (variant.repeat >= variant.waveform && variant.repeat < end) {
                        item.repeatAt = (variant.repeat - variant.waveform) / 2;
                    } else {
                        item.sharedRepeat = wordsFrom(variant.repeat, endOf(variant.repeat));
                    }
                }
                sequence.variants.push_back(std::move(item));
            }
            out.push_back(std::move(sequence));
        }
    }
    return result;
}

Result<Bytes> buildSsirSequences(const SsirSequences& table) {
    if (table.devices.empty()) {
        return makeError(ErrorCode::Format, "SsIr.bin: the sequence table has no devices");
    }

    // Проверка перед записью: то, что писатель не может представить, назван до байтов.
    std::size_t sequences = 0;
    std::size_t variants = 0;
    std::size_t signalWords = 0;
    for (const auto& device : table.devices) {
        sequences += device.size();
        for (const auto& sequence : device) {
            variants += sequence.variants.size();
            for (const auto& variant : sequence.variants) {
                if (variant.words.empty()) {
                    return makeError(ErrorCode::Format, "SsIr.bin: a variant has nothing to send");
                }
                if (!variant.sharedRepeat.empty()) {
                    return makeError(ErrorCode::Unsupported,
                                     "SsIr.bin: a shared repeat cannot be written - the variant "
                                     "keeps the words of another signal, not its sequence number");
                }
                signalWords += variant.words.size();
            }
        }
    }

    const std::size_t deviceCount = table.devices.size();
    // Корень идёт сразу после заголовка (u16 версия + u24 указатель), то есть с байта 5.
    const std::size_t rootAt = 5;
    const std::size_t deviceTablesAt = rootAt + 1 + 3 * deviceCount;
    const std::size_t recordsAt = deviceTablesAt + 3 * deviceCount + 3 * sequences;
    const std::size_t carriersAt = recordsAt + 5 * sequences + 9 * variants;
    const std::size_t signalsAt = carriersAt + 7 * sequences;
    if (signalsAt + 2 * signalWords > 0xFFFFFF) {
        return makeError(ErrorCode::Format, "SsIr.bin: the table does not fit in 24-bit offsets");
    }

    // Офсеты считаются в порядке размещения: сначала структуры, затем сигналы подряд.
    std::vector<std::size_t> deviceOffsets;
    std::vector<std::vector<std::size_t>> recordOffsets;
    std::vector<std::vector<std::size_t>> carrierOffsets;
    std::vector<std::vector<std::vector<std::size_t>>> variantOffsets;

    std::size_t deviceAt = deviceTablesAt;
    std::size_t recordAt = recordsAt;
    std::size_t carrierAt = carriersAt;
    std::size_t signalAt = signalsAt;
    for (const auto& device : table.devices) {
        deviceOffsets.push_back(deviceAt);
        deviceAt += 3 + 3 * device.size();
        auto& records = recordOffsets.emplace_back();
        auto& carriers = carrierOffsets.emplace_back();
        auto& signals = variantOffsets.emplace_back();
        for (const auto& sequence : device) {
            records.push_back(recordAt);
            recordAt += 5 + 9 * sequence.variants.size();
            carriers.push_back(carrierAt);
            carrierAt += 7;
            auto& perVariant = signals.emplace_back();
            for (const auto& variant : sequence.variants) {
                perVariant.push_back(signalAt);
                signalAt += 2 * variant.words.size();
            }
        }
    }

    Bytes out;
    out.reserve(signalsAt + 2 * signalWords);

    put16(out, 1);  // версия
    put24(out, static_cast<std::uint32_t>(rootAt));
    put8(out, static_cast<std::uint32_t>(deviceCount));
    for (const std::size_t offset : deviceOffsets) {
        put24(out, static_cast<std::uint32_t>(offset));
    }

    for (std::size_t d = 0; d < deviceCount; ++d) {
        put8(out, 0);
        put16(out, static_cast<std::uint32_t>(table.devices[d].size()));
        for (std::size_t s = 0; s < table.devices[d].size(); ++s) {
            put24(out, static_cast<std::uint32_t>(recordOffsets[d][s]));
        }
    }

    for (std::size_t d = 0; d < deviceCount; ++d) {
        for (std::size_t s = 0; s < table.devices[d].size(); ++s) {
            put8(out, 1);
            put24(out, static_cast<std::uint32_t>(carrierOffsets[d][s]));
            const auto& sequence = table.devices[d][s];
            put8(out, static_cast<std::uint32_t>(sequence.variants.size()));
            for (std::size_t v = 0; v < sequence.variants.size(); ++v) {
                const std::size_t signal = variantOffsets[d][s][v];
                put24(out, static_cast<std::uint32_t>(signal));
                // Точка повтора внутри своего сигнала; нет — указатель 0.
                const auto& variant = sequence.variants[v];
                const std::uint32_t repeatAt = variant.repeatAt
                    ? static_cast<std::uint32_t>(signal + 2 * *variant.repeatAt)
                    : 0U;
                put24(out, repeatAt);
                for (int i = 0; i < 3; ++i) {
                    put8(out, 0);
                }
            }
        }
    }

    for (std::size_t d = 0; d < deviceCount; ++d) {
        for (std::size_t s = 0; s < table.devices[d].size(); ++s) {
            put8(out, 0);
            put24(out, table.devices[d][s].carrierPeriodNs);
            put24(out, table.devices[d][s].carrierOnNs);
        }
    }

    for (const auto& device : table.devices) {
        for (const auto& sequence : device) {
            for (const auto& variant : sequence.variants) {
                for (const std::uint16_t word : variant.words) {
                    put16(out, word);
                }
            }
        }
    }

    return out;
}

SsirVariant variantFromSignal(const ir::IrSignal& signal) {
    SsirVariant variant;
    for (const int duration : signal.durations) {
        const int length = std::abs(duration);
        if (length == 0) {
            continue;
        }
        // Длинную длительность — равными словами: подряд идущие слова одного вида
        // пульт складывает, как в encodeRawEntry().
        const int parts = (length + kMaxWordDuration - 1) / kMaxWordDuration;
        for (int i = 0; i < parts; ++i) {
            const int part = length / parts + (i < length % parts ? 1 : 0);
            variant.words.push_back(static_cast<std::uint16_t>(part | (duration > 0 ? 0x8000 : 0)));
        }
    }
    return variant;
}

SsirSequence sequenceFromSignal(const ir::IrSignal& signal) {
    SsirSequence sequence;
    sequence.carrierPeriodNs = static_cast<std::uint32_t>(
        std::lround(1e9 / std::max<std::uint32_t>(signal.frequency, 1)));
    sequence.carrierOnNs = sequence.carrierPeriodNs / 2;
    auto variant = variantFromSignal(signal);
    if (!variant.words.empty()) {
        // Конец сегмента: mark 1 мкс и нулевое слово (см. firstFrameSignal()).
        // Два push_back вместо insert(end(), {...}): GCC 13 на -O3 ошибочно
        // сообщает -Warray-bounds про vector::insert с initializer_list;
        // в GCC 14 предупреждение исчезает (прогон CI 49517944520, джоба Linux).
        variant.words.push_back(static_cast<std::uint16_t>(0x0001));
        variant.words.push_back(static_cast<std::uint16_t>(0x0000));
    }
    sequence.variants.push_back(std::move(variant));
    return sequence;
}

std::optional<ir::IrSignal> firstFrameSignal(const SsirSequence& sequence) {
    if (sequence.variants.empty()) {
        return std::nullopt;
    }
    ir::IrSignal signal;
    signal.frequency = sequence.frequency() != 0 ? sequence.frequency() : 38000;

    const auto& words = sequence.variants.front().words;
    bool seenMark = false;
    for (std::size_t i = 0; i < words.size(); ++i) {
        const std::uint16_t word = words[i];
        // Конец сегмента: пауза 1 мкс и нулевое слово.
        if (word == 0x0001 && i + 1 < words.size() && words[i + 1] == 0) {
            break;
        }
        if (word == 0) {
            break;
        }
        const bool mark = (word & 0x8000) != 0;
        const int duration = word & 0x7FFF;
        if (!mark && !seenMark) {
            continue; // задержка перед нажатием
        }
        seenMark = seenMark || mark;
        const int value = mark ? duration : -duration;
        if (!signal.durations.empty() && (signal.durations.back() > 0) == mark) {
            signal.durations.back() += value; // длинная пауза записана несколькими словами
        } else {
            signal.durations.push_back(value);
        }
    }
    if (!seenMark) {
        return std::nullopt;
    }
    return signal;
}

} // namespace harmony::formats
