#include "../app/src/widgets/protocolCommandDialog.h"
#include <QApplication>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QLabel>
#include <gtest/gtest.h>

TEST(ProtocolCommandDialog, ThreeInputFormatsStayEditableAndSynchronize) {
    harmony::app::ProtocolCommandDialog dialog("TV", {}, "Custom", std::nullopt);
    auto* protocol = dialog.findChild<QComboBox*>("commandProtocol");
    auto* addressEdit = dialog.findChild<QLineEdit*>("commandAddress");
    auto* commandEdit = dialog.findChild<QLineEdit*>("commandCode");
    auto* raw = dialog.findChild<QLineEdit*>("commandRaw");
    auto* bits = dialog.findChild<QLineEdit*>("commandBits");
    auto* save = dialog.findChild<QPushButton*>("primaryButton");
    ASSERT_NE(save, nullptr);
    EXPECT_EQ(dialog.findChild<QComboBox*>("commandName")->currentText(), "Custom");
    EXPECT_FALSE(save->isEnabled());
    for (const auto* field : {addressEdit, commandEdit, raw, bits}) {
        ASSERT_NE(field, nullptr);
        EXPECT_TRUE(field->isEnabled());
        EXPECT_FALSE(field->isReadOnly());
    }
    protocol->setCurrentIndex(protocol->findData("NEC (extended)"));
    addressEdit->setText("0x6DD2");
    commandEdit->setText("0x0F");
    EXPECT_EQ(raw->text(), "0xF00F6DD2");
    EXPECT_EQ(bits->text(), "0x4BB6F00F (32)");
    EXPECT_TRUE(dialog.findChild<QLabel*>("commandStatus")->text().isEmpty());
    EXPECT_TRUE(save->isEnabled());
    const auto preview = qEnvironmentVariable("HARMONY_ZONE_PREVIEW_DIR");
    if (!preview.isEmpty()) {
        dialog.show();
        QApplication::processEvents();
        EXPECT_TRUE(dialog.grab().save(preview + "/manual-command.png"));
    }
    bits->setText("0x4BB6F00F (31)");
    EXPECT_FALSE(save->isEnabled());
    EXPECT_TRUE(raw->text().isEmpty());
    bits->setText("01001011 10110110 11110000 00001111");
    ASSERT_TRUE(save->isEnabled());
    ASSERT_TRUE(QMetaObject::invokeMethod(bits, "editingFinished"));
    EXPECT_EQ(bits->text(), "0x4BB6F00F (32)");
    bits->setText("0x4BB6F00F");
    EXPECT_TRUE(save->isEnabled());
    EXPECT_EQ(addressEdit->text(), "0x6DD2");
    EXPECT_EQ(commandEdit->text(), "0x0F");
    raw->setText("0x1F00F6DD2");
    EXPECT_FALSE(save->isEnabled());
    raw->setText("0xF00F6DD2");
    ASSERT_TRUE(save->isEnabled());
    EXPECT_EQ(bits->text(), "0x4BB6F00F (32)");
    quint32 address = 0, command = 0;
    QObject::connect(&dialog, &harmony::app::ProtocolCommandDialog::commandReady,
                     [&](const QString&, const QString&, quint32 a, quint32 c) { address = a; command = c; });
    save->click();
    EXPECT_EQ(address, 0x6DD2U);
    EXPECT_EQ(command, 0x0FU);
}

TEST(ProtocolCommandDialog, RawKeepsExtendedAddressEvenWhenFrameAlsoFitsNec) {
    harmony::app::ProtocolCommandDialog dialog("TV", {}, "Custom", std::nullopt);
    auto* protocol = dialog.findChild<QComboBox*>("commandProtocol");
    protocol->setCurrentIndex(protocol->findData("NEC (extended)"));
    dialog.findChild<QLineEdit*>("commandRaw")->setText("0xF708FB04");
    EXPECT_EQ(dialog.findChild<QLineEdit*>("commandAddress")->text(), "0xFB04");
}

TEST(ProtocolCommandDialog, SaveNextFromRawKeepsAddressAndIncrementsCommand) {
    harmony::app::ProtocolCommandDialog dialog("TV", {}, "PowerOn", std::nullopt);
    dialog.findChild<QLineEdit*>("commandRaw")->setText("0xF708FB04");
    dialog.findChild<QPushButton*>("commandSaveNext")->click();
    EXPECT_EQ(dialog.findChild<QLineEdit*>("commandAddress")->text(), "0x04");
    EXPECT_EQ(dialog.findChild<QLineEdit*>("commandCode")->text(), "0x09");
}

TEST(ProtocolCommandDialog, ContentFits) {
    harmony::app::ProtocolCommandDialog dialog("TV", {}, "PowerOn", std::nullopt);
    dialog.show();
    QApplication::processEvents();
    for (const auto* label : dialog.findChildren<QLabel*>()) {
        if (label->isVisible()) { EXPECT_TRUE(dialog.rect().contains(QRect(label->mapTo(&dialog, QPoint()), label->size()))); }
    }
}
