#include "harmony/core/formats/arch14Build.h"
#include "harmony/core/formats/binaryHid.h"
#include "harmony/core/formats/container.h"
#include "harmony/core/formats/ezhex.h"
#include "harmony/core/formats/remoteCapture.h"
#include "dumpFiles.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using namespace harmony::formats;
using harmony::Result;

namespace {
/// Синтетическая toggle-команда: удержание, отпускание и начальная пауза различаются.
Arch14IrCommand command() {
    return {.prefix = {4, 2, 3, 4, 5}, .periodNs = 26316, .halfPeriodNs = 8772,
            .variants = {
                {{100, 0x8230, 560, 0x8230}, std::vector<std::uint16_t>{0x8456, 500}, std::nullopt},
                {{200, 0x8345, 600, 0x8345}, std::vector<std::uint16_t>{0x8567, 600},
                 std::vector<std::uint16_t>{0x8123, 1000}}}};
}

/// Сопоставляет нативные данные, а не только первый декодированный кадр.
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

/// Тестовый образ содержит только таблицу команд; это не конфигурация для записи.
Result<Bytes> commandsImage(const std::vector<std::vector<Arch14IrCommand>>& devices) {
    auto blocks = buildArch14Commands("ir", devices, 10);
    if (!blocks) return std::unexpected(blocks.error());
    Arch14Layout layout;
    layout.capacity = 0x200000;
    layout.blocks = std::move(*blocks);
    layout.sections[4] = Arch14Reference{"ir:flat", 0};
    layout.sections[5] = Arch14Reference{"ir:devices", 0};
    return buildArch14Image(layout);
}
} // namespace

TEST(Arch14Build, PreservesAllPhasesCarrierAndDeviceCommandOrder) {
    auto other = command();
    other.variants.resize(1);
    other.variants[0].hold = std::vector<std::uint16_t>{};
    const std::vector<std::vector<Arch14IrCommand>> devices{{command(), other}, {}, {other}};
    const auto image = commandsImage(devices);
    ASSERT_TRUE(image) << image.error().message;
    const auto frame = parseContainer(*image);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->base, kArch14Base);
    EXPECT_EQ(frame->family->architecture, 14);
    const auto decoded = readArch14Commands(*image);
    ASSERT_TRUE(decoded) << decoded.error().message;
    ASSERT_EQ(decoded->size(), devices.size());
    for (std::size_t i = 0; i < devices.size(); ++i) {
        ASSERT_EQ((*decoded)[i].size(), devices[i].size());
        for (std::size_t j = 0; j < devices[i].size(); ++j) sameCommand(devices[i][j], (*decoded)[i][j]);
    }
}

TEST(Arch14Build, ResolvesForwardAndInteriorPointersAfterWindowAlignment) {
    Arch14Layout layout;
    layout.capacity = 0x20000;
    layout.blocks = {
        {.name = "large", .bytes = Bytes(0x10000 - 0x5f - 1, 0), .fixups = {{0, {"target", 2}}}},
        {.name = "target", .bytes = {1, 2, 3, 4}, .fixups = {}}};
    layout.sections[0] = Arch14Reference{"large", 0};
    layout.sections[1] = Arch14Reference{"target", 0};
    const auto image = buildArch14Image(layout);
    ASSERT_TRUE(image) << image.error().message;
    const auto frame = parseContainer(*image);
    ASSERT_TRUE(frame);
    EXPECT_EQ(frame->sections[1], 0x10000);
    EXPECT_EQ((*image)[0x5f], 2);
    EXPECT_EQ((*image)[0x60], 0);
    EXPECT_EQ((*image)[0x61], 4);
    EXPECT_EQ((*image)[0x10002], 3);
}

TEST(Arch14Build, RejectsUnresolvedOverlappingAndOutOfBoundsPointers) {
    Arch14Layout layout;
    layout.capacity = 1024;
    layout.blocks = {{.name = "a", .bytes = Bytes(8), .fixups = {{0, {"missing", 0}}}}};
    EXPECT_FALSE(buildArch14Image(layout));
    layout.blocks[0].fixups = {{0, {"a", 8}}};
    EXPECT_FALSE(buildArch14Image(layout));
    layout.blocks[0].fixups = {{6, {"a", 0}}};
    EXPECT_FALSE(buildArch14Image(layout));
    layout.blocks[0].fixups = {{0, {"a", 4}}, {2, {"a", 0}}};
    EXPECT_FALSE(buildArch14Image(layout));
    layout.blocks[0].fixups = {{0, {"a", 4}}};
    EXPECT_TRUE(buildArch14Image(layout));
    layout.blocks.push_back(layout.blocks.front());
    EXPECT_FALSE(buildArch14Image(layout));
}

TEST(Arch14Build, RejectsCapacityOverflowAndSectionOrder) {
    Arch14Layout layout;
    layout.capacity = 0;
    EXPECT_FALSE(buildArch14Image(layout));
    layout.capacity = 1024;
    layout.blocks = {{.name = "a", .bytes = Bytes(8), .fixups = {}},
                     {.name = "b", .bytes = Bytes(8), .fixups = {}}};
    layout.sections[0] = Arch14Reference{"b", 0};
    layout.sections[1] = Arch14Reference{"a", 0};
    EXPECT_FALSE(buildArch14Image(layout));
    layout.sections[0] = Arch14Reference{"a", 0};
    layout.sections[1] = Arch14Reference{"b", 0};
    ASSERT_TRUE(buildArch14Image(layout));
    layout.capacity = 0x5f + 16 + 5; // место для суммы и маркера тоже обязательно
    EXPECT_FALSE(buildArch14Image(layout));
}

TEST(Arch14Build, RejectsSilentTruncationOfIrData) {
    auto ir = command();
    ir.variants[0].press.push_back(0);
    EXPECT_FALSE(buildArch14Command("x", ir));
    ir = command();
    ir.variants[0].press.resize(8192, 1);
    EXPECT_FALSE(buildArch14Command("x", ir));
    ir = command();
    ir.variants.push_back(ir.variants[0]);
    EXPECT_FALSE(buildArch14Command("x", ir));
    ir = command();
    ir.periodNs = 0x1000000;
    EXPECT_FALSE(buildArch14Command("x", ir));
    EXPECT_FALSE(buildArch14Commands("x", std::vector<std::vector<Arch14IrCommand>>(256), 10));
    EXPECT_FALSE(buildArch14Commands("x", {std::vector<Arch14IrCommand>(257, command())}, 10));
    EXPECT_FALSE(buildArch14Commands("x", {}, 0xffffff));
}

TEST(Arch14Build, RebuildsEveryCommandFromLocal665CaptureWithoutWaveformLoss) {
    const auto file = harmony::test::dumpFile("Json/665", "*.remote.json");
    if (file.empty()) GTEST_SKIP() << "Local Harmony 665 capture is absent";
    const auto capture = parseRemoteCapture(harmony::test::readText(file));
    ASSERT_TRUE(capture) << capture.error().message;
    const auto ezhex = parseEzHex(capture->data);
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    const auto original = readArch14Commands(ezhex->payload);
    ASSERT_TRUE(original) << original.error().message;
    ASSERT_FALSE(original->empty());
    const auto image = commandsImage(*original);
    ASSERT_TRUE(image) << image.error().message;
    const auto rebuilt = readArch14Commands(*image);
    ASSERT_TRUE(rebuilt) << rebuilt.error().message;
    ASSERT_EQ(original->size(), rebuilt->size());
    for (std::size_t i = 0; i < original->size(); ++i) {
        ASSERT_EQ((*original)[i].size(), (*rebuilt)[i].size());
        for (std::size_t j = 0; j < (*original)[i].size(); ++j) {
            SCOPED_TRACE("device " + std::to_string(i) + " command " + std::to_string(j));
            sameCommand((*original)[i][j], (*rebuilt)[i][j]);
        }
    }
    // Независимый читатель приложения должен увидеть те же данные, что в исходном дампе.
    const auto importedOriginal = importBinaryHid(ezhex->payload, "665");
    const auto importedRebuilt = importBinaryHid(*image, "665");
    ASSERT_TRUE(importedOriginal) << importedOriginal.error().message;
    ASSERT_TRUE(importedRebuilt) << importedRebuilt.error().message;
    ASSERT_EQ(importedOriginal->model.devices.size(), importedRebuilt->model.devices.size());
    for (std::size_t i = 0; i < importedOriginal->model.devices.size(); ++i) {
        const auto& a = importedOriginal->model.devices[i].commands;
        const auto& b = importedRebuilt->model.devices[i].commands;
        ASSERT_EQ(a.size(), b.size());
        for (std::size_t j = 0; j < a.size(); ++j) {
            const auto before = nlohmann::json::parse(a[j].native);
            const auto after = nlohmann::json::parse(b[j].native);
            EXPECT_EQ(before["blocks"], after["blocks"]);
            EXPECT_EQ(before["frequency"], after["frequency"]);
        }
    }
}

namespace {
/// Пересобирает только исполняемые таблицы; изображения и экраны здесь не создаются.
Result<Bytes> runtimeImage(const Arch14Runtime& runtime) {
    auto blocks = buildArch14Runtime("runtime", runtime);
    if (!blocks) return std::unexpected(blocks.error());
    Arch14Layout layout;
    layout.capacity = 0x200000;
    layout.blocks = std::move(*blocks);
    layout.sections[9] = Arch14Reference{"runtime:contexts", 0};
    layout.sections[10] = Arch14Reference{"runtime:objects", 0};
    layout.sections[13] = Arch14Reference{"runtime:states", 0};
    return buildArch14Image(layout);
}
}

TEST(Arch14Build, PreservesConditionalActionsLongContextsAndStateTransitions) {
    const Arch14Runtime runtime{
        .contexts = {{false, {{std::nullopt, 0x81, {1, 0x7f}}}},
                     {true, {{0x17, 0x82, {0xfffe, 0xa4}}}}, {true, {}}},
        .objects = {{{0xfb01, 0x1f}, {0x8001, 0x71}, {4, 0x7f}, {0xff00, 0x1f}}, {}},
        .stateHeader = {1, 1, 1},
        .states = {{0, 1, 0, {{0, 0, 1, {0, 0x7f}}, {3, 1, 0, {1, 0x7f}}}},
                   {0, 300, 0x42, {{7, 0xfffe, 300, {0x0100, 0x7d}}}}}};
    const auto image = runtimeImage(runtime);
    ASSERT_TRUE(image) << image.error().message;
    const auto decoded = readArch14Runtime(*image);
    ASSERT_TRUE(decoded) << decoded.error().message;
    EXPECT_EQ(*decoded, runtime);
    auto invalid = runtime;
    invalid.contexts[0].keys[0].flags = 0;
    EXPECT_FALSE(buildArch14Runtime("x", invalid));
    invalid = runtime;
    invalid.objects[0].resize(256);
    EXPECT_FALSE(buildArch14Runtime("x", invalid));
}

TEST(Arch14Build, RebuildsLocal665RuntimeWithoutDroppingConditionsOrStateChanges) {
    const auto file = harmony::test::dumpFile("Json/665", "*.remote.json");
    if (file.empty()) GTEST_SKIP() << "Local Harmony 665 capture is absent";
    const auto capture = parseRemoteCapture(harmony::test::readText(file));
    ASSERT_TRUE(capture) << capture.error().message;
    const auto ezhex = parseEzHex(capture->data);
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    const auto original = readArch14Runtime(ezhex->payload);
    ASSERT_TRUE(original) << original.error().message;
    ASSERT_FALSE(original->states.empty());
    ASSERT_FALSE(original->objects.empty());
    ASSERT_FALSE(original->contexts.empty());
    const auto image = runtimeImage(*original);
    ASSERT_TRUE(image) << image.error().message;
    const auto rebuilt = readArch14Runtime(*image);
    ASSERT_TRUE(rebuilt) << rebuilt.error().message;
    EXPECT_EQ(*rebuilt, *original);
}

namespace {
/// Пересобирает только экранные таблицы; остальные секции здесь не создаются.
Result<Bytes> screensImage(const Arch14Screens& screens) {
    auto blocks = buildArch14Screens("screens", screens);
    if (!blocks) return std::unexpected(blocks.error());
    Arch14Layout layout;
    layout.capacity = 0x200000;
    layout.blocks = std::move(*blocks);
    layout.sections[6] = Arch14Reference{"screens:modes", 0};
    layout.sections[8] = Arch14Reference{"screens:lists", 0};
    layout.sections[11] = Arch14Reference{"screens:programs", 0};
    layout.sections[17] = Arch14Reference{"screens:pictures", 0};
    return buildArch14Image(layout);
}

/// Инструкция с одним opcode; остальные поля заполняются по смыслу.
Arch14ScreenInstruction instruction(std::uint8_t opcode) {
    Arch14ScreenInstruction value;
    value.opcode = opcode;
    return value;
}

/// Небольшая модель со всеми ссылками: текст, картинка, переключатель и ветвь перехода.
Arch14Screens sampleScreens() {
    Arch14Screens screens;
    screens.startup = {{0x0102, 0x7f}, {0xfffe, 0x07}};
    Arch14Mode mode;
    mode.list.entries = {{std::nullopt, 0x81, {1, 0x7f}}, {std::nullopt, 0x06, {0, 0x00}}};
    Arch14ModePage first;
    first.list.longForm = true;
    first.list.entries = {{0x17, 0x82, {2, 0xa4}}};
    first.program = 0;
    Arch14ModePage second;
    second.list.longForm = true;
    second.program = 1;
    mode.pages = {first, second};
    screens.modes = {mode};
    auto inlineText = instruction(5);
    inlineText.position = {5, 6};
    inlineText.text = {0x16, 0x17, 0x18};
    auto picture = instruction(2);
    picture.position = {7, 8};
    auto textRef = instruction(4);
    textRef.position = {9, 10};
    textRef.textRef = {1, 0};
    auto jump = instruction(20);
    jump.program = 3;
    Arch14ScreenProgram page0;
    page0.instructions = {inlineText, picture, textRef, jump};
    auto otherText = instruction(5);
    otherText.text = {0x20, 0x21};
    Arch14ScreenProgram page1;
    page1.instructions = {otherText, instruction(0)};
    auto branch = instruction(18);
    branch.state = 3;
    branch.cases = {{1, 3}};
    branch.ranges = {{2, 5, 3}};
    Arch14ScreenProgram switchProgram;
    switchProgram.instructions = {branch, instruction(0)};
    auto font = instruction(16);
    font.font = 2;
    auto action = instruction(17);
    action.action = {0x0102, 0x7f};
    Arch14ScreenProgram arm;
    arm.instructions = {font, action, instruction(0)};
    screens.programs = {page0, page1, switchProgram, arm};
    screens.table = {0, 2};
    screens.pictures = {0x12, 0x34, 0xaa, 0xbb, 0xcc, 0xdd};
    return screens;
}
} // namespace

TEST(Arch14Build, PreservesScreenTagsSwitchesAndTextReferences) {
    const auto screens = sampleScreens();
    const auto image = screensImage(screens);
    ASSERT_TRUE(image) << image.error().message;
    const auto decoded = readArch14Screens(*image);
    ASSERT_TRUE(decoded) << decoded.error().message;
    EXPECT_EQ(*decoded, screens);
}

TEST(Arch14Build, RejectsScreenModelsThatCannotRoundTrip) {
    auto invalid = sampleScreens();
    invalid.programs[0].instructions.clear();
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.programs[3].instructions.back().opcode = 16;
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.modes[0].list.longForm = false;
    invalid.modes[0].list.entries.clear();
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.programs[0].instructions[2].textRef = {0, 1};
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.programs[0].instructions[1].picture = 4;
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.programs[2].instructions[0].cases[0].value = 256;
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.programs[0].instructions.back() = instruction(23);
    EXPECT_FALSE(buildArch14Screens("x", invalid));
    invalid = sampleScreens();
    invalid.table = {0};
    EXPECT_FALSE(buildArch14Screens("x", invalid));
}

TEST(Arch14Build, RebuildsLocal665ScreensWithoutLosingProgramsOrReferences) {
    const auto file = harmony::test::dumpFile("Json/665", "*.remote.json");
    if (file.empty()) GTEST_SKIP() << "Local Harmony 665 capture is absent";
    const auto capture = parseRemoteCapture(harmony::test::readText(file));
    ASSERT_TRUE(capture) << capture.error().message;
    const auto ezhex = parseEzHex(capture->data);
    ASSERT_TRUE(ezhex) << ezhex.error().message;
    const auto original = readArch14Screens(ezhex->payload);
    ASSERT_TRUE(original) << original.error().message;
    ASSERT_FALSE(original->modes.empty());
    ASSERT_FALSE(original->programs.empty());
    ASSERT_FALSE(original->table.empty());
    ASSERT_FALSE(original->pictures.empty());
    const auto image = screensImage(*original);
    ASSERT_TRUE(image) << image.error().message;
    const auto rebuilt = readArch14Screens(*image);
    ASSERT_TRUE(rebuilt) << rebuilt.error().message;
    ASSERT_EQ(rebuilt->modes.size(), original->modes.size());
    ASSERT_EQ(rebuilt->programs.size(), original->programs.size());
    ASSERT_EQ(rebuilt->table.size(), original->table.size());
    EXPECT_EQ(*rebuilt, *original);
}
