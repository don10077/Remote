/**
 * @file notSentTest.cpp
 * @brief Тесты пометки «не отправлять на пульт».
 */

#include "configFixtures.h"

#include "harmony/core/configDocument.h"

#include <gtest/gtest.h>

#include <algorithm>

using namespace harmony;

namespace {

constexpr const char* kTv = harmony::test::kTvId;         ///< Телевизор — в активности 300
constexpr const char* kUnused = harmony::test::kPlayerId; ///< Плеер — в активности 300 не участвует

ConfigDocument openSample() {
    return harmony::test::configFixture();
}

/// Первая обычная активность (не «выключить всё»).
std::string firstActivity(const ConfigDocument& document) {
    for (const auto& activity : document.model().activities) {
        if (!activity.isPowerOff()) {
            return activity.id;
        }
    }
    return {};
}

/// Что получит пульт.
ConfigDocument remoteCopy(const ConfigDocument& document) {
    auto bytes = document.toEzHex(true);
    EXPECT_TRUE(bytes) << (bytes ? "" : bytes.error().message);
    auto copy = ConfigDocument::fromEzHex(*bytes, "remote");
    EXPECT_TRUE(copy);
    return std::move(*copy);
}

} // namespace

TEST(NotSent, MarkSurvivesAndUnmarkRestoresTheFile) {
    ConfigDocument document = openSample();
    const model::RemoteConfig originalModel = document.model();
    const std::string activity = firstActivity(document);
    ASSERT_TRUE(document.setDeviceNotSent(kUnused, true));
    ASSERT_TRUE(document.setActivityNotSent(activity, true));
    EXPECT_TRUE(document.model().findDevice(kUnused)->notSent);
    EXPECT_TRUE(document.model().findActivity(activity)->notSent);
    EXPECT_TRUE(document.hasNotSent());

    // Пометка — комментарий; переживает сохранение и чтение.
    const std::string marked = document.toXml();
    EXPECT_NE(marked.find("<!--harmony:not-sent-->"), std::string::npos);
    auto reopened = ConfigDocument::fromXml(marked, "x");
    ASSERT_TRUE(reopened);
    EXPECT_TRUE(reopened->model().findDevice(kUnused)->notSent);
    EXPECT_TRUE(reopened->model().findActivity(activity)->notSent);

    // Сняли — файл снова означает то же, что исходный. Текст сверяется через модель, а не
    // байт в байт: после правки модели XML собирается писателем в его форме (решение P3/P4).
    ASSERT_TRUE(document.setDeviceNotSent(kUnused, false));
    ASSERT_TRUE(document.setActivityNotSent(activity, false));
    EXPECT_FALSE(document.hasNotSent());
    auto restored = ConfigDocument::fromXml(document.toXml(), "x");
    ASSERT_TRUE(restored) << restored.error().message;
    EXPECT_EQ(restored->model(), originalModel);
    // Повторная пометка не дублируется.
    ASSERT_TRUE(document.setDeviceNotSent(kUnused, true));
    ASSERT_TRUE(document.setDeviceNotSent(kUnused, true));
    const std::string twice = document.toXml();
    EXPECT_EQ(twice.find("harmony:not-sent"), twice.rfind("harmony:not-sent"));
}

TEST(NotSent, NamesTheDeviceThatHoldsTheActivity) {
    ConfigDocument document = openSample();
    const model::Activity* watchTv = document.model().findActivity(harmony::test::kActivityId);
    ASSERT_NE(watchTv, nullptr);
    EXPECT_TRUE(document.model().notSentDevicesOf(*watchTv).empty());

    ASSERT_TRUE(document.setDeviceNotSent(kTv, true));
    ASSERT_TRUE(document.setDeviceNotSent(kUnused, true)); // активности не нужен — в причины не попадает
    watchTv = document.model().findActivity(harmony::test::kActivityId); // правка перечитала модель
    const auto blocking = document.model().notSentDevicesOf(*watchTv);
    ASSERT_EQ(blocking.size(), 1U);
    EXPECT_EQ(blocking.front()->id, kTv);
}

TEST(NotSent, DeviceTakesItsActivitiesAlong) {
    ConfigDocument document = openSample();
    const auto users = document.activitiesUsingDevice(kTv);
    ASSERT_FALSE(users.empty());
    ASSERT_TRUE(document.setDeviceNotSent(kTv, true));
    const auto held = document.activitiesNotSent();
    EXPECT_EQ(held.size(), users.size());

    EXPECT_FALSE(document.activeConfiguration());
    EXPECT_FALSE(document.toEzHex(true));
    for (const auto& id : held) ASSERT_TRUE(document.setActivityNotSent(id, true));
    const ConfigDocument remote = remoteCopy(document);
    EXPECT_EQ(remote.model().findDevice(kTv), nullptr);
    for (const auto& id : held) EXPECT_EQ(remote.model().findActivity(id), nullptr);

    // Ничего не ссылается на убранное; у пульта лишних ошибок нет.
    EXPECT_EQ(remote.toXml().find(std::string("<DeviceId>") + kTv + "</DeviceId>"), std::string::npos);
    EXPECT_LE(countProblems(remote.check(), Problem::Severity::Error),
              countProblems(document.check(), Problem::Severity::Error));
    EXPECT_EQ(remote.toXml().find("harmony:not-sent"), std::string::npos);

    // В файл (не на пульт) уходит всё, с пометкой.
    auto saved = document.toEzHex(false);
    ASSERT_TRUE(saved);
    auto whole = ConfigDocument::fromEzHex(*saved, "file");
    ASSERT_TRUE(whole);
    ASSERT_NE(whole->model().findDevice(kTv), nullptr);
    EXPECT_TRUE(whole->model().findDevice(kTv)->notSent);
}

TEST(NotSent, ActivityAloneAndPowerOffRefused) {
    ConfigDocument document = openSample();
    const std::string activity = firstActivity(document);
    ASSERT_TRUE(document.setActivityNotSent(activity, true));
    EXPECT_EQ(document.activitiesNotSent(), std::vector<std::string>{activity});
    const ConfigDocument remote = remoteCopy(document);
    EXPECT_EQ(remote.model().findActivity(activity), nullptr);
    EXPECT_EQ(remote.model().devices.size(), document.model().devices.size());

    std::string powerOff;
    for (const auto& item : document.model().activities) {
        if (item.isPowerOff()) {
            powerOff = item.id;
        }
    }
    EXPECT_EQ(document.setActivityNotSent(powerOff, true).error().code, ErrorCode::Unsupported);
    EXPECT_EQ(document.setDeviceNotSent("nope", true).error().code, ErrorCode::NotFound);
}

TEST(NotSent, ProjectAndExportHaveDifferentContentsWithoutChangingTheProject) {
    auto source = openSample();
    ASSERT_TRUE(source.setActivityNotSent(harmony::test::kDvdActivityId, true));
    ASSERT_TRUE(source.setDeviceNotSent(kUnused, true));
    const auto saved = source.toProjectJson();
    ASSERT_TRUE(saved) << saved.error().message;
    auto project = ConfigDocument::fromProjectJson(*saved);
    ASSERT_TRUE(project) << project.error().message;
    auto active = project->activeConfiguration();
    ASSERT_TRUE(active) << active.error().message;
    EXPECT_EQ(active->model().findDevice(kUnused), nullptr);
    EXPECT_EQ(active->model().findActivity(harmony::test::kDvdActivityId), nullptr);
    EXPECT_NE(active->model().findActivity(harmony::test::kActivityId), nullptr);
    EXPECT_NE(project->model().findDevice(kUnused), nullptr);
    EXPECT_TRUE(project->model().findDevice(kUnused)->notSent);
    EXPECT_TRUE(project->model().findActivity(harmony::test::kDvdActivityId)->notSent);
    ASSERT_TRUE(project->setDeviceNotSent(kUnused, false));
    ASSERT_TRUE(project->setActivityNotSent(harmony::test::kDvdActivityId, false));
    auto restored = project->activeConfiguration();
    ASSERT_TRUE(restored);
    EXPECT_EQ(restored->model().devices.size(), source.model().devices.size());
    EXPECT_EQ(restored->model().activities.size(), source.model().activities.size());
}

TEST(NotSent, ProjectSaveAndReopenKeepLocationAndDisabledElements) {
    harmony::test::TempFolder folder("project-json");
    const auto path = folder.path() / "project.harmony.json";
    auto source = openSample();
    ASSERT_TRUE(source.setDeviceNotSent(kUnused, true));
    ASSERT_TRUE(source.setExportTargetRemote("1100"));
    const auto saved = source.saveAsProject(path);
    ASSERT_TRUE(saved) << saved.error().message;
    auto loaded = ConfigDocument::open(path);
    ASSERT_TRUE(loaded) << loaded.error().message;
    EXPECT_EQ(loaded->location(), path);
    EXPECT_EQ(loaded->projectFile(), path);
    EXPECT_EQ(loaded->exportTargetRemote(), "1100");
    ASSERT_TRUE(loaded->setDeviceLabel(kUnused, "Сохранённое устройство"));
    ASSERT_TRUE(loaded->save());
    auto again = ConfigDocument::open(path);
    ASSERT_TRUE(again);
    EXPECT_EQ(again->model().findDevice(kUnused)->label, "Сохранённое устройство");
    EXPECT_TRUE(again->model().findDevice(kUnused)->notSent);
}
