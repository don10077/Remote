/** @file remoteModelChangeTest.cpp
 * @brief A6: сводка смены модели до подтверждения, без изменения назначений.
 */
#include "../app/src/widgets/remoteProfileDialog.h"
#include "../app/src/remoteResources.h"
#include "harmony/core/model/remoteConfig.h"
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace {
namespace app = harmony::app;

/// Синтетические назначения: два вне модели 650, одно допустимое, одна экранная кнопка.
harmony::model::RemoteConfig assignments() {
    harmony::model::RemoteConfig config;
    harmony::model::Device device;
    device.id = "device";
    harmony::model::ControlGroup group;
    group.name = "HardButtons";
    harmony::model::Button outside;
    outside.name = "SoftRight4";
    outside.actionId = "device_Home_Hold";
    group.buttons.push_back(outside);
    auto allowed = outside;
    allowed.name = "Play";
    group.buttons.push_back(allowed);
    auto screen = outside;
    screen.name.clear();
    group.buttons.push_back(screen);
    auto empty = outside;
    empty.name = "MissingButUnassigned";
    empty.actionId.clear();
    group.buttons.push_back(empty);
    device.controlGroups.push_back(group);
    config.devices.push_back(device);
    harmony::model::Activity activity;
    activity.id = "activity";
    group.buttons = {outside};
    activity.controlGroups.push_back(group);
    config.activities.push_back(activity);
    return config;
}

class RemoteModelChange : public testing::Test {
protected:
    QTemporaryDir root;
    void SetUp() override {
        ASSERT_TRUE(root.isValid());
        ASSERT_TRUE(app::remoteResources::reload(root.path()).isEmpty());
    }
    void TearDown() override { app::remoteResources::reload(root.path()); }
};

TEST_F(RemoteModelChange, ChangesTargetWhenMigrationIsUnsupported) {
    const auto config = assignments();
    app::RemoteProfileDialog dialog("885", nullptr, &config);
    auto* models = dialog.findChild<QComboBox*>();
    auto* summary = dialog.findChild<QLabel*>("modelChangeSummary");
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    ASSERT_NE(models, nullptr);
    ASSERT_NE(summary, nullptr);
    ASSERT_NE(buttons, nullptr);
    auto* confirm = buttons->button(QDialogButtonBox::Ok);
    EXPECT_TRUE(summary->isHidden());
    EXPECT_TRUE(confirm->isEnabled());

    models->setCurrentIndex(models->findData("665"));
    EXPECT_FALSE(summary->isHidden());
    EXPECT_FALSE(summary->text().isEmpty());
    ASSERT_TRUE(confirm->isEnabled());
    confirm->click();
    EXPECT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_EQ(dialog.selectedRemote(), "665");
}

TEST_F(RemoteModelChange, CancellationKeepsAssignmentsAndSelectionIsOnlyAProposal) {
    const auto config = assignments();
    app::RemoteProfileDialog dialog("885", nullptr, &config);
    auto* models = dialog.findChild<QComboBox*>();
    ASSERT_NE(models, nullptr);
    models->setCurrentIndex(models->findData("1100"));
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    ASSERT_NE(buttons, nullptr);
    buttons->button(QDialogButtonBox::Cancel)->click();
    EXPECT_EQ(dialog.result(), QDialog::Rejected);
    EXPECT_EQ(config.devices.front().controlGroups.front().buttons.front().name, "SoftRight4");
}

TEST_F(RemoteModelChange, ChoiceWithoutDocumentShowsNoChangeSummary) {
    app::RemoteProfileDialog dialog("885");
    auto* models = dialog.findChild<QComboBox*>();
    auto* summary = dialog.findChild<QLabel*>("modelChangeSummary");
    ASSERT_NE(models, nullptr);
    ASSERT_NE(summary, nullptr);
    models->setCurrentIndex(models->findData("650"));
    EXPECT_TRUE(summary->isHidden());
}

TEST_F(RemoteModelChange, ConfirmationStartsMigrationForSupportedTargets) {
    const auto config = assignments();
    app::RemoteProfileDialog dialog("900", nullptr, &config);
    auto* models = dialog.findChild<QComboBox*>();
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    ASSERT_NE(models, nullptr);
    ASSERT_NE(buttons, nullptr);
    ASSERT_EQ(buttons->buttons().size(), 2);
    auto* confirm = buttons->button(QDialogButtonBox::Ok);
    const auto ordinaryText = confirm->text();

    models->setCurrentIndex(models->findData("665"));
    EXPECT_TRUE(confirm->isEnabled());
    EXPECT_EQ(confirm->text(), ordinaryText);
    models->setCurrentIndex(models->findData("1100"));
    ASSERT_TRUE(confirm->isEnabled());
    EXPECT_EQ(confirm->text(), ordinaryText);
    confirm->click();
    EXPECT_EQ(dialog.result(), app::RemoteProfileDialog::Migrate);
    EXPECT_EQ(dialog.selectedRemote(), "1100");
}

TEST_F(RemoteModelChange, EmptyDocumentCanChangeToAnotherModelWithoutMigration) {
    const harmony::model::RemoteConfig empty;
    app::RemoteProfileDialog dialog("900", nullptr, &empty);
    auto* models = dialog.findChild<QComboBox*>();
    auto* buttons = dialog.findChild<QDialogButtonBox*>();
    ASSERT_NE(models, nullptr);
    ASSERT_NE(buttons, nullptr);
    models->setCurrentIndex(models->findData("1100"));
    buttons->button(QDialogButtonBox::Ok)->click();
    EXPECT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_EQ(dialog.selectedRemote(), "1100");
}
} // namespace
