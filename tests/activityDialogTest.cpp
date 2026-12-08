#include "configFixtures.h"

#include "../app/src/widgets/activityDialog.h"
#include "../app/src/widgets/startStepsEditor.h"

#include "harmony/core/macro.h"

#include <QComboBox>
#include <QLineEdit>
#include <QRect>
#include <QSize>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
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
    ASSERT_EQ(tabs->count(), 3);
    EXPECT_EQ(tabs->tabText(1), QString("Start actions"));
    EXPECT_FALSE(dialog.compositionChanged());
    EXPECT_TRUE(dialog.propertyChanges().empty());

    auto* table = tabs->widget(2)->findChild<QTableWidget*>();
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

TEST(ActivityDialog, ParametersTabShowsSections) {
    // UI1: вкладка «Параметры» активности — пять разделов; заголовки — строки на всю ширину
    // таблицы (span 2), первая строка таблицы — заголовок первого раздела.
    const auto document = harmony::test::openFixture(harmony::test::kConfigXml);
    const auto* activity = document.model().findActivity(harmony::test::kActivityId);
    ASSERT_NE(activity, nullptr);
    harmony::app::ActivityDialog dialog(document, activity);

    const auto* tabs = dialog.findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    auto* table = tabs->widget(2)->findChild<QTableWidget*>();
    ASSERT_NE(table, nullptr);

    int headings = 0;
    bool firstRowIsHeading = false;
    for (int row = 0; row < table->rowCount(); ++row) {
        const bool heading = table->columnSpan(row, 0) == 2;
        if (heading) {
            ++headings;
            EXPECT_FALSE(table->item(row, 0)->text().isEmpty()) << "пустой заголовок в строке " << row;
        }
        if (row == 0) firstRowIsHeading = heading;
    }
    EXPECT_EQ(headings, 5) << "в таблице активности ровно пять заголовков разделов";
    EXPECT_TRUE(firstRowIsHeading);
}

TEST(ActivityDialog, ParametersTabShowsDescriptionsUnderNames) {
    // UI2: под названием видно описание (вторая роль ячейки), строка выше однострочной;
    // неизвестное свойство — вторая строка «Edited as text».
    auto document = harmony::test::openFixture(harmony::test::kConfigXml);
    ASSERT_TRUE(document.setProperty(harmony::PropertyScope::Activity, harmony::test::kActivityId, "SomethingNew",
                                     "42"));
    const auto* activity = document.model().findActivity(harmony::test::kActivityId);
    ASSERT_NE(activity, nullptr);
    harmony::app::ActivityDialog dialog(document, activity);

    const auto* tabs = dialog.findChild<QTabWidget*>();
    ASSERT_NE(tabs, nullptr);
    auto* table = tabs->widget(2)->findChild<QTableWidget*>();
    ASSERT_NE(table, nullptr);

    int knownRow = -1, unknownRow = -1, headingRow = -1;
    for (int row = 0; row < table->rowCount(); ++row) {
        auto* item = table->item(row, 0);
        ASSERT_NE(item, nullptr);
        if (item->toolTip().startsWith("PowerOffUnusedDevices")) knownRow = row;
        if (item->text() == QLatin1String("SomethingNew")) unknownRow = row;
        if (headingRow < 0 && table->columnSpan(row, 0) == 2) headingRow = row;
    }
    ASSERT_GE(knownRow, 0);
    ASSERT_GE(unknownRow, 0);
    ASSERT_GE(headingRow, 0);

    const auto* delegate = qobject_cast<const QStyledItemDelegate*>(table->itemDelegateForColumn(0));
    ASSERT_NE(delegate, nullptr);
    QStyleOptionViewItem option;
    option.font = table->font();
    option.rect = QRect(0, 0, 320, 40);
    const QSize withDescription = delegate->sizeHint(option, table->model()->index(knownRow, 0));
    const QSize withoutDescription = delegate->sizeHint(option, table->model()->index(headingRow, 0));
    EXPECT_GT(withDescription.height(), withoutDescription.height())
        << "строка с описанием выше однострочной";

    EXPECT_FALSE(table->item(knownRow, 0)->data(Qt::UserRole + 1).toString().isEmpty())
        << "у известного свойства есть описание во второй роли";
    EXPECT_EQ(table->item(unknownRow, 0)->data(Qt::UserRole + 1).toString(), QLatin1String("Edited as text"));
}

TEST(ActivityDialog, ShowsStartStepsOfExistingActivity) {
    harmony::ConfigDocument document = harmony::test::configFixture();
    harmony::ActivityDraft draft =
        harmony::draftOf(*document.model().findActivity(harmony::test::kActivityId));
    const harmony::Macro extra{
        {harmony::test::kTvId, harmony::StateStep::press("Home")},
        {harmony::test::kTvId, harmony::StateStep::pause(500)},
    };
    draft.startSteps = extra;
    ASSERT_TRUE(document.updateActivity(harmony::test::kActivityId, draft, false));

    const auto* activity = document.model().findActivity(harmony::test::kActivityId);
    ASSERT_NE(activity, nullptr);
    harmony::app::ActivityDialog dialog(document, activity);

    const auto* steps = dialog.findChild<harmony::app::StartStepsEditor*>();
    ASSERT_NE(steps, nullptr);
    EXPECT_EQ(steps->steps(), extra) << "шаги не должны теряться при открытии окна";
    EXPECT_FALSE(steps->changed());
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
