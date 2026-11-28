#include "configFixtures.h"

#include "../app/src/widgets/activityDialog.h"

#include <QComboBox>
#include <QLineEdit>
#include <QTableWidget>
#include <QTabWidget>
#include <gtest/gtest.h>

TEST(ActivityDialog, ChangingParametersDoesNotChangeComposition) {
    const auto document = harmony::test::openFixture(harmony::test::kConfigXml);
    const auto* activity = document.model().findActivity(harmony::test::kActivityId);
    ASSERT_NE(activity, nullptr);
    harmony::app::ActivityDialog dialog(document, activity);

    const auto* tabs = dialog.findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    ASSERT_EQ(tabs->count(), 2);
    EXPECT_FALSE(dialog.compositionChanged());
    EXPECT_TRUE(dialog.propertyChanges().empty());

    auto* table = tabs->widget(1)->findChild<QTableWidget*>();
    ASSERT_NE(table, nullptr);
    QComboBox* choice = nullptr;
    for (int row = 0; row < table->rowCount(); ++row) {
        if (table->item(row, 0)->toolTip().startsWith("PowerOffUnusedDevices")) {
            choice = qobject_cast<QComboBox*>(table->cellWidget(row, 1));
            break;
        }
    }
    ASSERT_NE(choice, nullptr);
    choice->setCurrentIndex(choice->findData(choice->currentData().toString() == "true"
                                                  ? QString("false") : QString("true")));

    EXPECT_FALSE(dialog.compositionChanged());
    const auto changes = dialog.propertyChanges();
    ASSERT_EQ(changes.size(), 1U);
    EXPECT_EQ(changes.front().name, "PowerOffUnusedDevices");
    dialog.accept();
    EXPECT_EQ(dialog.result(), QDialog::Accepted);
}

TEST(DeviceProperties, EditsIdentitySeparatelyFromParameters) {
    const auto document = harmony::test::openFixture(harmony::test::kConfigXml);
    const std::string id = harmony::test::kReceiverId;
    harmony::app::PropertiesDialog dialog(document, id, QString("Receiver"));
    const auto* tabs = dialog.findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    ASSERT_EQ(tabs->count(), 2);
    EXPECT_FALSE(dialog.deviceDetailsChange());
    EXPECT_TRUE(dialog.editor().changes().empty());

    const auto fields = tabs->widget(0)->findChildren<QLineEdit*>();
    ASSERT_EQ(fields.size(), 3);
    fields[0]->setText(QString("Media player"));
    fields[1]->setText(QString("Dune"));
    fields[2]->setText(QString("Max 8K"));
    auto* types = tabs->widget(0)->findChild<QComboBox*>();
    ASSERT_NE(types, nullptr);
    types->setCurrentIndex(types->findData(QString("MediaCenterPC")));

    const auto edited = dialog.deviceDetailsChange();
    ASSERT_TRUE(edited);
    EXPECT_EQ(edited->label, "Media player");
    EXPECT_EQ(edited->manufacturer, "Dune");
    EXPECT_EQ(edited->model, "Max 8K");
    EXPECT_EQ(edited->type, "MediaCenterPC");
    EXPECT_TRUE(dialog.editor().changes().empty());
}
