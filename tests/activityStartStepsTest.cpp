/**
 * @file activityStartStepsTest.cpp
 * @brief Действия при запуске активности: преобразование шагов и правка через черновик.
 *
 * Проверяется на конфигурации, собранной в коде (правило 19).
 */

#include "configFixtures.h"

#include "harmony/core/activityDraft.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/macro.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

using harmony::ActivityDraft;
using harmony::ConfigDocument;
using harmony::ErrorCode;
using harmony::Macro;
using harmony::MacroStep;
using harmony::StateStep;

namespace {

using harmony::test::kActivityId;
using harmony::test::kReceiverId;
using harmony::test::kTvId;

const harmony::model::Activity& activity(const ConfigDocument& document) {
    return *document.model().findActivity(kActivityId);
}

StateStep setValue(std::string state, std::string value) {
    StateStep step;
    step.kind = StateStep::Kind::SetValue;
    step.state = std::move(state);
    step.value = std::move(value);
    return step;
}

StateStep heldFor(std::string command, int ms) {
    StateStep step = StateStep::held(std::move(command));
    step.durationMs = ms;
    return step;
}

} // namespace

TEST(ActivityStartSteps, MacroAndActionsRoundTrip) {
    const Macro steps{
        {kTvId, StateStep::press("Home")},
        {kTvId, heldFor("PowerToggle", 2000)},
        {kReceiverId, StateStep::pause(700)},
        {kTvId, setValue("Input", "HDMI1")},
    };

    const auto actions = harmony::actionStepsOf(steps);
    ASSERT_EQ(actions.size(), steps.size());
    EXPECT_EQ(actions[0].parameters[2], (harmony::model::Property{"Modifier", "Press"}));
    EXPECT_EQ(actions[1].parameters[2], (harmony::model::Property{"Modifier", "Hold"}));
    EXPECT_EQ(actions[1].parameters[3], (harmony::model::Property{"Duration", "2000"}));
    EXPECT_EQ(harmony::macroOf(actions), steps);
}

TEST(ActivityStartSteps, UpdateReplacesExtraStepsAndKeepsInputs) {
    ConfigDocument document = harmony::test::configFixture();
    ActivityDraft draft = harmony::draftOf(activity(document));
    const Macro extra{
        {kTvId, StateStep::press("Home")},
        {kTvId, StateStep::held("PowerToggle")},
        {kTvId, StateStep::pause(500)},
    };
    draft.startSteps = extra;

    ASSERT_TRUE(document.updateActivity(kActivityId, draft, false));

    const auto& updated = activity(document);
    const Macro all = harmony::macroOf(updated.steps);
    ASSERT_EQ(all.size(), extra.size() + 1U) << "вход остаётся первым шагом";
    EXPECT_EQ(all.front().step.kind, StateStep::Kind::SetValue);
    EXPECT_EQ(all.front().step.value, "HDMI3");
    const Macro tail(all.begin() + 1, all.end());
    EXPECT_EQ(tail, extra);
    EXPECT_EQ(updated.inputs, (std::vector<std::pair<std::string, std::string>>{{kTvId, "HDMI3"}}));

    // Hold доходит до файла как Modifier=Hold, а не превращается в обычное нажатие.
    const std::string xml = document.toXml();
    EXPECT_NE(xml.find("<Parameter name=\"Modifier\">Hold</Parameter>"), std::string::npos);
}

TEST(ActivityStartSteps, UnknownCommandIsRejected) {
    ConfigDocument document = harmony::test::configFixture();
    ActivityDraft draft = harmony::draftOf(activity(document));
    draft.startSteps = Macro{{kTvId, StateStep::press("NoSuchCommand")}};

    EXPECT_EQ(document.updateActivity(kActivityId, draft, false).error().code, ErrorCode::NotFound);
}

TEST(ActivityStartSteps, StepsOfRemovedDevicesAreDropped) {
    ConfigDocument document = harmony::test::configFixture();
    ActivityDraft draft = harmony::draftOf(activity(document));
    const Macro extra{
        {kTvId, StateStep::press("Home")},
        {kReceiverId, StateStep::press("Mute")},
    };
    draft.startSteps = extra;
    ASSERT_TRUE(document.updateActivity(kActivityId, draft, false));

    ActivityDraft without = harmony::draftOf(activity(document));
    std::erase(without.devices, kReceiverId);
    without.volumeDevice = kTvId;
    without.startSteps = extra;
    ASSERT_TRUE(document.updateActivity(kActivityId, without, false));

    const Macro steps = harmony::macroOf(activity(document).steps);
    EXPECT_TRUE(std::ranges::none_of(steps, [](const MacroStep& item) { return item.deviceId == kReceiverId; }));
}
