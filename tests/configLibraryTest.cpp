/**
 * @file configLibraryTest.cpp
 * @brief U10 п. 2: имя файла резервной копии — «backup-<id модели>-<дата>», без имени модели
 * в значении по умолчанию (правило 6).
 *
 * Префикс даёт модель документа: вызов `MainWindow` передаёт её, а функция библиотеки больше
 * не знает ни одной модели. Старые файлы с прежним префиксом в программе не ищутся —
 * их находит пользователь в папке копий, поэтому теста на поиск нет (записано в отчёте).
 */

#include "../app/src/appSettings.h"
#include "../app/src/configLibrary.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace {
namespace library = harmony::app::library;
namespace settings = harmony::app::settings;

/// Настройки на время теста — во временной папке, чтобы не трогать настройки пользователя
/// и не создавать «Документы/Harmony/BackUp» (папка копий создаётся при первом обращении).
class ScopedSettings {
public:
    explicit ScopedSettings(QTemporaryDir& dir)
        : organization_(QCoreApplication::organizationName()),
          application_(QCoreApplication::applicationName()),
          format_(QSettings::defaultFormat()) {
        QCoreApplication::setOrganizationName("HarmonyGuiTests");
        QCoreApplication::setApplicationName("ConfigLibraryTest");
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        settings::setBackupFolder(dir.path());
    }

    ~ScopedSettings() {
        QSettings().sync();
        QCoreApplication::setOrganizationName(organization_);
        QCoreApplication::setApplicationName(application_);
        QSettings::setDefaultFormat(format_);
    }

private:
    QString organization_;
    QString application_;
    QSettings::Format format_;
};
} // namespace

TEST(ConfigLibrary, BackupFileIsNamedByModelDocument) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ScopedSettings scoped(dir);

    const QString file = library::newBackupFile("885");
    const QString name = QFileInfo(file).fileName();
    EXPECT_TRUE(name.startsWith(QStringLiteral("backup-885-"))) << qPrintable(name);
    EXPECT_EQ(QFileInfo(file).suffix(), QStringLiteral("EZHex"));
    EXPECT_EQ(QFileInfo(file).path(), dir.path());
}

// Правило 6: имени модели в коде нет, поэтому и значения по умолчанию «harmony900» быть не
// может. Без модели документа начало имени — нейтральное слово.
TEST(ConfigLibrary, DefaultPrefixIsNotAModelName) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    ScopedSettings scoped(dir);

    const QString name = QFileInfo(library::newBackupFile()).fileName();
    EXPECT_TRUE(name.startsWith(QStringLiteral("backup-"))) << qPrintable(name);
    EXPECT_FALSE(name.contains(QStringLiteral("900"))) << qPrintable(name);
}
