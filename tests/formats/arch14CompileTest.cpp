#include "harmony/core/formats/arch14Compile.h"
#include "harmony/core/formats/container.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/remoteCapture.h"
#include "dumpFiles.h"
#include <gtest/gtest.h>
#include <algorithm>

using namespace harmony::formats;
using harmony::Result;

namespace {

/// Сопоставляет нативные данные команды (как в arch14BuildTest.cpp).
void sameCommand(const Arch14IrCommand& a, const Arch14IrCommand& b) {
    EXPECT_EQ(a.prefix, b.prefix);
    EXPECT_EQ(a.periodNs, b.periodNs);
    EXPECT_EQ(a.halfPeriodNs, b.halfPeriodNs);
    ASSERT_EQ(a.variants.size(), b.variants.size());
    for (std::size_t i = 0; i < a.variants.size(); ++i) {
        EXPECT_EQ(a.variants[i].press, b.variants[i].press);
        EXPECT_EQ(a.variants[i].hold, b.variants[i].hold);
        EXPECT_EQ(a.variants[i].release, b.variants[i].release);
    }
}

std::uint32_t u24(const Bytes& data, std::size_t at) {
    return static_cast<std::uint32_t>(data[at]) |
           (static_cast<std::uint32_t>(data[at + 1]) << 8) |
           (static_cast<std::uint32_t>(data[at + 2]) << 16);
}

const Arch14CarriedChunk* findCarried(const Arch14CompileReport& report, std::string_view name) {
    for (const auto& chunk : report.carried)
        if (chunk.name == name) return &chunk;
    return nullptr;
}

/// Полный round-trip: IR совпадает, перенесённое байт-в-байт, fixup'и применены.
void runRoundTrip(const Bytes& payload) {
    const auto compiled = compileArch14Image(payload);
    ASSERT_TRUE(compiled) << compiled.error().message;
    const Bytes& image = compiled->image;
    const Arch14CompileReport& report = compiled->report;

    // Новый образ разбирается как arch 14 с той же базой.
    const auto frameOld = parseContainer(payload);
    ASSERT_TRUE(frameOld) << frameOld.error().message;
    const auto frameNew = parseContainer(image);
    ASSERT_TRUE(frameNew) << frameNew.error().message;
    EXPECT_EQ(frameNew->base, kArch14Base);
    EXPECT_EQ(frameNew->family->architecture, 14);

    // 1. Команды, время выполнения и экраны совпадают с оригиналом.
    const auto commandsOld = readArch14Commands(payload);
    const auto commandsNew = readArch14Commands(image);
    ASSERT_TRUE(commandsOld) << commandsOld.error().message;
    ASSERT_TRUE(commandsNew) << commandsNew.error().message;
    ASSERT_EQ(commandsOld->size(), commandsNew->size());
    for (std::size_t i = 0; i < commandsOld->size(); ++i) {
        SCOPED_TRACE("устройство " + std::to_string(i));
        ASSERT_EQ((*commandsOld)[i].size(), (*commandsNew)[i].size());
        for (std::size_t j = 0; j < (*commandsOld)[i].size(); ++j)
            sameCommand((*commandsOld)[i][j], (*commandsNew)[i][j]);
    }
    const auto runtimeOld = readArch14Runtime(payload);
    const auto runtimeNew = readArch14Runtime(image);
    ASSERT_TRUE(runtimeOld) << runtimeOld.error().message;
    ASSERT_TRUE(runtimeNew) << runtimeNew.error().message;
    EXPECT_EQ(*runtimeNew, *runtimeOld);
    const auto screensOld = readArch14Screens(payload);
    const auto screensNew = readArch14Screens(image);
    ASSERT_TRUE(screensOld) << screensOld.error().message;
    ASSERT_TRUE(screensNew) << screensNew.error().message;
    EXPECT_EQ(*screensNew, *screensOld);

    // 2. Префикс и каждый перенесённый блок — байт-в-байт по смещениям отчёта,
    //    кроме полей fixup'ов: туда компоновщик вписал новые адреса.
    ASSERT_FALSE(report.carried.empty());
    for (const auto& chunk : report.carried) {
        SCOPED_TRACE(chunk.name);
        const std::size_t size = chunk.oldEnd - chunk.oldBegin;
        ASSERT_LE(chunk.newBegin, image.size());
        ASSERT_LE(size, image.size() - chunk.newBegin);
        ASSERT_LE(chunk.fixupTo, size);
        const auto seg = [&](std::size_t from, std::size_t to) {
            EXPECT_TRUE(std::equal(payload.begin() + static_cast<std::ptrdiff_t>(chunk.oldBegin + from),
                                   payload.begin() + static_cast<std::ptrdiff_t>(chunk.oldBegin + to),
                                   image.begin() + static_cast<std::ptrdiff_t>(chunk.newBegin + from)))
                << chunk.name << " bytes " << from << ".." << to;
        };
        seg(0, chunk.fixupFrom);
        seg(chunk.fixupTo, size);
    }
    EXPECT_NE(findCarried(report, "prefix"), nullptr);
    const auto* carry6 = findCarried(report, "carry:slot6");
    ASSERT_NE(carry6, nullptr);

    // 3. Заголовок слота 4: первые 125 байт совпадают (первый статус-экран сохранён).
    const auto old4 = containerSectionRange(*frameOld, 4);
    const auto new4 = containerSectionRange(*frameNew, 4);
    ASSERT_TRUE(old4);
    ASSERT_TRUE(new4);
    EXPECT_TRUE(std::equal(payload.begin() + static_cast<std::ptrdiff_t>(old4->begin),
                           payload.begin() + static_cast<std::ptrdiff_t>(old4->begin) + 125,
                           image.begin() + static_cast<std::ptrdiff_t>(new4->begin)));

    // 4. Слот 7: цели в новой перенесённой области, смещение от начала сохранено.
    const auto old7 = containerSectionRange(*frameOld, 7);
    const auto new7 = containerSectionRange(*frameNew, 7);
    ASSERT_TRUE(old7);
    ASSERT_TRUE(new7);
    const std::size_t count7 = static_cast<std::size_t>(payload[old7->begin]) |
                               (static_cast<std::size_t>(payload[old7->begin + 1]) << 8);
    ASSERT_EQ(report.remappedSlot7, count7);
    const std::size_t carry6Old = kArch14Base + carry6->oldBegin;
    const std::size_t carry6New = kArch14Base + carry6->newBegin;
    for (std::size_t i = 0; i < count7; ++i) {
        SCOPED_TRACE("slot 7 record " + std::to_string(i));
        const std::uint32_t oldTarget = u24(payload, old7->begin + 2 + 3 * i);
        const std::uint32_t newTarget = u24(image, new7->begin + 2 + 3 * i);
        ASSERT_GE(newTarget, carry6New);
        ASSERT_LT(newTarget, carry6New + (carry6->oldEnd - carry6->oldBegin));
        EXPECT_EQ(newTarget - carry6New, oldTarget - carry6Old);
    }

    // 5. Слот 15: цели в перенесённом слоте 14, смещение сохранено.
    const auto* carry14 = findCarried(report, "carry:slot:14");
    ASSERT_NE(carry14, nullptr);
    const auto old15 = containerSectionRange(*frameOld, 15);
    const auto new15 = containerSectionRange(*frameNew, 15);
    ASSERT_TRUE(old15);
    ASSERT_TRUE(new15);
    const std::size_t count15 = payload[old15->begin];
    ASSERT_EQ(report.remappedSlot15, count15);
    const std::size_t carry14Old = kArch14Base + carry14->oldBegin;
    const std::size_t carry14New = kArch14Base + carry14->newBegin;
    for (std::size_t i = 0; i < count15; ++i) {
        SCOPED_TRACE("slot 15 record " + std::to_string(i));
        const std::uint32_t oldTarget = u24(payload, old15->begin + 1 + 3 * i);
        const std::uint32_t newTarget = u24(image, new15->begin + 1 + 3 * i);
        ASSERT_GE(newTarget, carry14New);
        ASSERT_LT(newTarget, carry14New + (carry14->oldEnd - carry14->oldBegin));
        EXPECT_EQ(newTarget - carry14New, oldTarget - carry14Old);
    }

    // 6. Отчёт: концы образов и заметки не пусты.
    EXPECT_EQ(report.oldEndAddress, frameOld->endAddress);
    EXPECT_GT(report.newEndAddress, kArch14Base);
    EXPECT_FALSE(report.notes.empty());
}

} // namespace

TEST(Arch14Compile, RoundTripsLocal665CaptureWithoutLoss) {
    const auto file = harmony::test::dumpFile("Json/665", "*.remote.json");
    if (file.empty()) GTEST_SKIP() << "Local Harmony 665 capture is absent";
    const auto capture = parseRemoteCapture(harmony::test::readText(file));
    ASSERT_TRUE(capture) << capture.error().message;
    const auto ezhex = parseEzHex(capture->data);
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    runRoundTrip(ezhex->payload);
}

TEST(Arch14Compile, RoundTripsPublic650Dump) {
    const auto file = harmony::test::dumpFile("EZHex/harmony650", "*.EZHex");
    if (file.empty()) GTEST_SKIP() << "Public Harmony 650 dump is absent";
    const auto ezhex = parseEzHex(harmony::test::readFile(file));
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    runRoundTrip(ezhex->payload);
}

TEST(Arch14Compile, RoundTripsCommunity600Dump) {
    const auto file = harmony::test::dumpFile("EZHex/harmony600", "*.ezhex");
    if (file.empty()) GTEST_SKIP() << "Community Harmony 600 dump is absent";
    const auto ezhex = parseEzHex(harmony::test::readFile(file));
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    runRoundTrip(ezhex->payload);
}

TEST(Arch14Compile, RejectsCarriedPointersThatLeaveTheirRegions) {
    // Мусор вместо образа: рамка не сходится.
    const Bytes junk(0x100, 0);
    EXPECT_FALSE(compileArch14Image(junk));

    const auto file = harmony::test::dumpFile("Json/665", "*.remote.json");
    if (file.empty()) GTEST_SKIP() << "Local Harmony 665 capture is absent";
    const auto capture = parseRemoteCapture(harmony::test::readText(file));
    ASSERT_TRUE(capture) << capture.error().message;
    const auto ezhex = parseEzHex(capture->data);
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    const Bytes& payload = ezhex->payload;
    const auto frame = parseContainer(payload);
    ASSERT_TRUE(frame) << frame.error().message;
    const auto range6 = containerSectionRange(*frame, 6);
    const auto range7 = containerSectionRange(*frame, 7);
    const auto range12 = containerSectionRange(*frame, 12);
    ASSERT_TRUE(range6);
    ASSERT_TRUE(range7);
    ASSERT_TRUE(range12);

    // Цель слота 7 в префикс: компилятор не умеет переразрешать такую ссылку.
    Bytes corrupted = payload;
    corrupted[range7->begin + 2] = 0x5f;
    corrupted[range7->begin + 3] = 0x00;
    corrupted[range7->begin + 4] = 0x03;
    EXPECT_FALSE(compileArch14Image(corrupted));

    // Цель слота 12 в старую область слота 6: вне префикса, перенос невозможен.
    corrupted = payload;
    const std::uint32_t intoSlot6 = kArch14Base + static_cast<std::uint32_t>(range6->begin);
    corrupted[range12->begin + 1] = static_cast<std::uint8_t>(intoSlot6);
    corrupted[range12->begin + 2] = static_cast<std::uint8_t>(intoSlot6 >> 8);
    corrupted[range12->begin + 3] = static_cast<std::uint8_t>(intoSlot6 >> 16);
    EXPECT_FALSE(compileArch14Image(corrupted));
}
