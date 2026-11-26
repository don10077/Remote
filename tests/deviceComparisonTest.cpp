/**
 * @file deviceComparisonTest.cpp
 * @brief Тесты сравнения команд устройств и копирования отмеченных команд.
 */

#include "configFixtures.h"

#include "harmony/core/configDocument.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace harmony;

namespace {

constexpr const char* kTv = harmony::test::kTvId; ///< Телевизор фикстуры

ConfigDocument openSample() {
    return harmony::test::configFixture();
}

/// NEC-сигнал адрес/команда.
ir::IrSignal nec(unsigned address, unsigned command) {
    ir::IrSignal s;
    s.frequency = 38000;
    s.durations = {9000, -4500};
    const unsigned value = address | ((~address & 0xFFu) << 8) | (command << 16) | ((~command & 0xFFu) << 24);
    for (int bit = 0; bit < 32; ++bit) {
        s.durations.push_back(560);
        s.durations.push_back(((value >> bit) & 1u) != 0 ? -1690 : -560);
    }
    s.durations.push_back(560);
    s.durations.push_back(-40000);
    return s;
}

const CommandComparison* find(const std::vector<CommandComparison>& list, const std::string& name) {
    const auto it = std::ranges::find(list, name, &CommandComparison::name);
    return it != list.end() ? &*it : nullptr;
}

} // namespace

TEST(DeviceComparison, StatusesAndSignals) {
    ConfigDocument document = openSample();
    auto a = document.createDevice({"A", "Television", "Acme", "1"});
    auto b = document.createDevice({"B", "Television", "Acme", "2"});
    ASSERT_TRUE(a && b);
    ASSERT_TRUE(document.learnCommand(*a, "Same", nec(4, 8)));
    ASSERT_TRUE(document.learnCommand(*b, "Same", nec(4, 8)));
    ASSERT_TRUE(document.learnCommand(*a, "Other", nec(4, 9)));
    ASSERT_TRUE(document.learnCommand(*b, "Other", nec(4, 10)));
    ASSERT_TRUE(document.learnCommand(*a, "mine", nec(4, 11)));
    ASSERT_TRUE(document.learnCommand(*b, "Theirs", nec(4, 12)));
    // Тот же сигнал, чуть иначе выученный (дрожание длительностей) — тоже «тот же».
    ir::IrSignal noisy = nec(4, 13);
    for (auto& d : noisy.durations) {
        d += d > 0 ? 40 : -40;
    }
    ASSERT_TRUE(document.learnCommand(*a, "Noisy", nec(4, 13)));
    ASSERT_TRUE(document.learnCommand(*b, "Noisy", noisy));

    const auto list = document.compareDeviceCommands(*a, *b);
    ASSERT_EQ(list.size(), 5U);
    EXPECT_EQ(list.front().name, "mine"); // по алфавиту без учёта регистра
    EXPECT_EQ(find(list, "Same")->status, CommandComparison::Status::Same);
    EXPECT_EQ(find(list, "Noisy")->status, CommandComparison::Status::Same);
    EXPECT_EQ(find(list, "Other")->status, CommandComparison::Status::Different);
    EXPECT_EQ(find(list, "mine")->status, CommandComparison::Status::OnlyFirst);
    EXPECT_EQ(find(list, "Theirs")->status, CommandComparison::Status::OnlySecond);
    EXPECT_NE(find(list, "Same")->first.find("NEC"), std::string::npos);
    EXPECT_TRUE(find(list, "mine")->second.empty());
    EXPECT_TRUE(document.compareDeviceCommands(*a, "nope").empty());
}

TEST(DeviceComparison, CopiesMarkedCommands) {
    ConfigDocument document = openSample();
    auto source = document.createDevice({"Source", "Television", "Acme", "S"});
    auto target = document.createDevice({"Copy", "Television", "Acme", "X"});
    ASSERT_TRUE(source && target);
    ASSERT_TRUE(document.learnCommand(*source, "VolumeUp", nec(2, 3)));
    ASSERT_TRUE(document.learnCommand(*source, "PowerOn", nec(2, 4)));
    ASSERT_TRUE(document.learnCommand(*source, "PowerOff", nec(2, 5)));
    ASSERT_TRUE(document.learnCommand(*source, "PowerToggle", nec(2, 6)));
    ASSERT_TRUE(document.learnCommand(*target, "VolumeUp", nec(1, 1))); // заменится
    const std::size_t errorsBefore = countProblems(document.check(), Problem::Severity::Error);

    auto copied = document.copyCommands(*source, *target, {"VolumeUp", "PowerOn", "PowerOff"});
    ASSERT_TRUE(copied) << copied.error().message;
    EXPECT_EQ(*copied, 3);
    const auto list = document.compareDeviceCommands(*source, *target);
    for (const char* name : {"VolumeUp", "PowerOn", "PowerOff"}) {
        ASSERT_NE(find(list, name), nullptr) << name;
        EXPECT_EQ(find(list, name)->status, CommandComparison::Status::Same) << name;
    }
    EXPECT_EQ(find(list, "PowerToggle")->status, CommandComparison::Status::OnlyFirst);
    // Команды питания — питание описано, как при обучении.
    auto states = document.deviceStates(*target);
    ASSERT_TRUE(states);
    EXPECT_EQ(states->power.mode, PowerSetup::Mode::Discrete);
    EXPECT_LE(countProblems(document.check(), Problem::Severity::Error), errorsBefore);
    // Сигнал скопированной команды — тот же.
    EXPECT_EQ(document.commandSignal(*source, "VolumeUp")->durations,
              document.commandSignal(*target, "VolumeUp")->durations);
}

TEST(DeviceComparison, RejectsBadArguments) {
    ConfigDocument document = openSample();
    EXPECT_EQ(document.copyCommands(kTv, "nope", {"VolumeUp"}).error().code, ErrorCode::NotFound);
    EXPECT_EQ(document.copyCommands(kTv, kTv, {"VolumeUp"}).error().code, ErrorCode::Format);
    auto target = document.createDevice({"Copy", "Television", "Acme", "X"});
    ASSERT_TRUE(target);
    EXPECT_EQ(document.copyCommands(kTv, *target, {"NoSuchCommand"}).error().code, ErrorCode::NotFound);
}

TEST(DeviceComparison, CopiesMissingScreenButtonsWithoutReplacingExistingAssignments) {
    ConfigDocument document = openSample();
    auto source = document.createDevice({"Source", "Television", "Acme", "S"});
    auto target = document.createDevice({"Target", "Television", "Acme", "T"});
    ASSERT_TRUE(source && target);
    ASSERT_TRUE(document.learnCommand(*source, "Input_HDMI", nec(2, 3)));
    ASSERT_TRUE(document.learnCommand(*target, "Input_HDMI", nec(2, 3)));
    ASSERT_TRUE(document.learnCommand(*source, "Subtitle", nec(2, 4)));
    const auto from = ButtonOwner::device(*source);
    const auto to = ButtonOwner::device(*target);
    ASSERT_TRUE(document.setSoftButton(from, 0, "HDMI", *source, "Input_HDMI"));
    ASSERT_TRUE(document.setSoftButton(from, 3, "Subtitles", *source, "Subtitle"));
    ASSERT_TRUE(document.setSoftButtonIcon(from, 3, "star"));
    ASSERT_TRUE(document.setSoftButton(to, 0, "TV input", *target, "Input_HDMI"));
    const std::string originalCode = document.model().findDevice(*target)->findCommand("Input_HDMI")->code;

    const auto before = document.compareDeviceCommands(*source, *target);
    const auto* input = find(before, "Input_HDMI");
    ASSERT_NE(input, nullptr);
    EXPECT_EQ(input->status, CommandComparison::Status::Same);
    ASSERT_EQ(input->firstButtons.size(), 1U);
    EXPECT_EQ(input->firstButtons.front().label, "HDMI");
    EXPECT_TRUE(input->missingOnSecond);

    auto copied = document.copyCommands(*source, *target, {"Subtitle"}, {"Input_HDMI", "Subtitle"});
    ASSERT_TRUE(copied) << copied.error().message;
    EXPECT_EQ(*copied, 1);
    EXPECT_EQ(document.model().findDevice(*target)->findCommand("Input_HDMI")->code, originalCode);
    const auto after = document.compareDeviceCommands(*source, *target);
    input = find(after, "Input_HDMI");
    ASSERT_NE(input, nullptr);
    EXPECT_FALSE(input->missingOnSecond);
    ASSERT_EQ(input->secondButtons.size(), 2U);
    EXPECT_EQ(input->secondButtons[0].label, "TV input");
    EXPECT_EQ(input->secondButtons[0].position, 0);
    EXPECT_EQ(input->secondButtons[1].label, "HDMI");
    EXPECT_EQ(input->secondButtons[1].position, 1);
    const auto* subtitle = find(after, "Subtitle");
    ASSERT_NE(subtitle, nullptr);
    ASSERT_EQ(subtitle->secondButtons.size(), 1U);
    EXPECT_EQ(subtitle->secondButtons.front().icon, "star");
    EXPECT_EQ(subtitle->secondButtons.front().position, 3);

    const std::string xml = document.toXml();
    ASSERT_TRUE(document.copyCommands(*source, *target, {}, {"Input_HDMI", "Subtitle"}));
    EXPECT_EQ(document.toXml(), xml);
}
